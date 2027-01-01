# wb-operator — `DeterministicRun` CRD + controller

The Helm chart (`deploy/k8s/charts/wb-runner`) runs one Job from a Chaos Mesh experiment. The
operator is the next step: a `DeterministicRun` custom resource that the controller turns into a
ConfigMap (the experiment), a Job (the runner), and a status block with the verdict.

```yaml
apiVersion: wb.dev/v1alpha1
kind: DeterministicRun
metadata: {name: io-fault}
spec:
  chaos: |                      # any Chaos Mesh experiment wb seed from-chaosmesh accepts
    apiVersion: chaos-mesh.org/v1alpha1
    kind: IOChaos
    metadata: {name: io-fault-example, annotations: {wb.dev/at: "10"}}
    spec: {action: fault, errno: 5, methods: [write, fsync], percent: 50, mode: one,
           selector: {labelSelectors: {app: web-show}}, volumePath: /var/run/data}
  workload:
    image: wb-runner:dev
    command: ["/opt/wb/harness/bin/target", "transact", "data.bin", "5"]
  repeat: 2
  expectExit: 3                    # IOChaos write EIO makes the example target exit 3
  nodeSelector: {kubernetes.io/hostname: egress-a}
status:
  phase: Succeeded
  planHash: e651df868b6fbd44        # FNV-1a of the compiled detsim-seed
  traceHash: caf75629bbc2ef12       # hash of the first repeat's trace
  match: true                       # every repeat produced the same trace
  message: 'RESULT: MATCH plan=e651df868b6fbd44 trace-hash=caf75629bbc2ef12 repeats=2'
```

## What the controller does

1. Creates `<name>-wb-chaos` (ConfigMap, `chaos.yaml` = `spec.chaos`).
2. Creates `<name>-wb` (Job, owned by the CR): the `wb-runner` image (`deploy/k8s/Dockerfile`)
   compiles the experiment with `wb seed from-chaosmesh`, runs `wb run --repeat N`, and writes
   `RESULT: MATCH plan=… trace-hash=…` to `/dev/termination-log`.
3. Reads the pod's termination message and writes `.status` (phase, planHash, traceHash, match).
   `RESULT: REFUSED` becomes `phase: Refused` — the experiment named something the seed cannot
   express.
4. `addSysPtrace` (default true) adds `CAP_SYS_PTRACE` to the runner container; set it to false
   in a namespace that enforces the Pod Security `baseline`/`restricted` profile only if you do
   not need the ptrace lane.
5. `expectExit` (default 0) is the target exit status that counts as success; `wb run` fails on unexpected non-zero exits, so set it when the injected fault is expected to make the target exit non-zero (the IOChaos sample uses 3).
6. `nodeSelector` pins the Job pod to matching nodes. Use it on multi-node clusters where a
   locally built `wb-runner` image is imported node-by-node (e.g. `kubernetes.io/hostname:
   egress-a`) or the run must land on a specific host. The image must exist on the selected
   node; `imagePullPolicy: Never` makes a missing import fail fast.

## Run it (out-of-cluster, no image build)

```bash
ftlc -std=gnu++23 -O2 -o bin/wb-operator main.cpp
kubectl apply -f config/crd/bases/wb.dev_deterministicruns.yaml
./bin/wb-operator &                     # uses KUBECONFIG, no webhook, no server
kubectl apply -f config/samples/deterministicrun.yaml
kubectl get wbrun -o wide               # Phase / Plan / Trace / Match columns
```

In-cluster: `config/rbac/role.yaml` has the ServiceAccount + ClusterRole it needs (CRs, Jobs,
ConfigMaps, Pods read). The workload image must be pullable by the cluster.

## Verified on a real API server (OrbStack k8s, 2027-01-01)

| step | result |
|---|---|
| CRD apply | `deterministicruns.wb.dev` created |
| controller (out-of-cluster) | created `<cr>-wb-chaos` ConfigMap + `<cr>-wb` Job; `.status.phase: Running` |
| runner image `wb-runner:dev` | **not present on the node** → pod `ErrImagePull` (image build needs registry access) |
| status path with a stub pod (`busybox:1.36` echoing the verdict) | `.status.phase: Succeeded`, `planHash: e651df868b6fbd44`, `traceHash: caf75629bbc2ef12`, `match: true` |

The one thing not exercised end to end is the real `wb-runner` image inside the pod — that is the
same gap as `deploy/k8s/README.md` (Docker Hub is blocked from Tenghu's Mac). The entrypoint
itself was run end-to-end on egress-a and printed `RESULT: MATCH plan=e651df868b6fbd44
trace-hash=caf75629bbc2ef12 repeats=2`.

## Layout

```text
main.cpp               the whole controller: KUBECONFIG / in-cluster config, HTTP/JSON client,
                       reconciler (ConfigMap -> Job -> status), verdict parsing
config/crd/bases/      the CRD (schema, status subresource, printer columns)
config/rbac/role.yaml  ServiceAccount + ClusterRole + binding
config/samples/        one DeterministicRun
```

The controller is C++23 built by FTLC (the Go api/v1alpha1 types, controller-runtime reconciler
and `cmd/main.go` were ported and removed). Plain-HTTP API servers are spoken to directly over
a socket; HTTPS endpoints shell out to `curl` for the transport (the kubeconfig CA, client cert
or token is written to a temp file for curl). There is no controller-gen in the repo; the CRD
YAML is hand-kept.

Verified against the live k3s on egress-a (2027-01-01, C++ operator, HTTPS + client
certificate). The first attempt had two bugs, both fixed in `main.cpp`:
kubeconfig values were sliced with wrong offsets (base64 `client-certificate-data` /
`client-key-data` came out garbled, so curl rejected the client cert) and the Job volume was
written as `volumeSource.configMap` instead of a top-level `configMap`, so the pod started
with an empty `/chaos` (`wb: no chaos document at /chaos/chaos.yaml`). After the fixes:

```sh
$ KUBECONFIG=/etc/rancher/k3s/k3s.yaml ./bin/wb-operator &      # server=https://127.0.0.1:6443
$ kubectl apply -f deploy/operator/config/samples/deterministicrun.yaml
deterministicrun.wb.dev/io-fault created
$ kubectl get deterministicruns -o wide
NAME       PHASE       PLAN               TRACE              MATCH
io-fault   Succeeded   13af225fcf727719   f062df27544f8efc   true
$ kubectl get jobs
NAME          STATUS     COMPLETIONS   DURATION   AGE
io-fault-wb   Complete   1/1           3s         41s
$ kubectl get deterministicrun io-fault -o yaml | sed -n '/^status:/,$p'
status:
  jobName: io-fault-wb
  match: true
  message: 'RESULT: MATCH plan=13af225fcf727719 trace-hash=f062df27544f8efc repeats=2'
  observedGeneration: 1
  phase: Succeeded
  planHash: 13af225fcf727719
  traceHash: f062df27544f8efc
```

The same controller also passed a mock-API run (plain HTTP) exercising the same ConfigMap →
Job → status path. What is still not exercised: running the operator *inside* the cluster
(`config/rbac/role.yaml` + the service-account token path) and the `Refused`/`Failed`
verdict branches against a live pod.

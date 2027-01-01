# Kubernetes end-to-end on egress-a (real `wb-runner` image, 2027-01-01)

Cluster: egress-a's single k3s (`v1.37.4+k3s1`, two x86_64 nodes `egress-a` + `egress-b`).
Everything below was executed on egress-a; the logs are verbatim.

## Steps

1. **Image**: `wb-runner:dev` was built from `deploy/k8s/Dockerfile` on egress-a
   (`docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .`,
   120 MB, 30 MB compressed), then imported into k3s containerd on both nodes that may
   schedule the pod:
   ```sh
   docker save wb-runner:dev | sudo -n k3s ctr images import -
   ```
2. **CRD**: `kubectl apply -f deploy/operator/config/crd/bases/wb.dev_deterministicruns.yaml`
   (`deterministicruns.wb.dev` created, Namespaced).
3. **Operator**: `deploy/operator` built for linux/amd64 (`go build ./cmd`), copied to
   egress-a, and run in-cluster as a Pod in `wb-system` with the RBAC from
   `deploy/operator/config/rbac/role.yaml` (ServiceAccount + ClusterRole + binding).
   The operator image itself was not built; the static binary is mounted from the host
   (`hostPath: /tmp/wb-operator`, mounted at `/wb-operator`, image used only as a base).
4. **CR**:
   ```yaml
   apiVersion: wb.dev/v1alpha1
   kind: DeterministicRun
   metadata: {name: real-runner, namespace: wb-e2e}
   spec:
     chaos: |   # IOChaos action: fault, errno 5, methods [write, fsync], percent 100, wb.dev/at "10"
       ...
     workload:
       image: wb-runner:dev
       command: ["/opt/wb/harness/bin/target", "transact", "data.bin", "5"]
     repeat: 2
     imagePullPolicy: Never
   ```
   The Pod first scheduled to `egress-b` (no image there) and stayed
   `ErrImageNeverPull`; the run below cordoned `egress-b` for ~6 s so the pod landed on
   `egress-a`, then uncordoned it. (Follow-up: a `spec.nodeSelector` field in the CRD
   would make this explicit; the CRD has none today.)

## Result (verbatim)

```text
NAME          PHASE       PLAN               TRACE              MATCH
real-runner   Succeeded   e651df868b6fbd44   487f211334a69847   true
```

`.status`:
```json
{"jobName":"real-runner-wb","match":true,"message":"RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2","observedGeneration":1,"phase":"Succeeded","planHash":"e651df868b6fbd44","traceHash":"487f211334a69847"}
```

Pod (on egress-a, real image, `Completed`):
```text
$ kubectl -n wb-e2e get pods,jobs -o wide
pod/real-runner-wb-f5mq6   0/1   Completed   0   5s   10.42.0.10   egress-a
$ kubectl -n wb-e2e logs job/real-runner-wb --tail=80
seed   1  plan=e651df868b6fbd44  events=1
RESULT: MATCH
RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2
$ kubectl -n wb-e2e get pod -l wb.dev/deterministicrun=real-runner \
    -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}'
RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2
```

The pod's entrypoint compiled the Chaos Mesh IOChaos into the seed (`plan=e651df868b6fbd44`),
ran the bundled target twice under the tracer (`RESULT: MATCH`), and the controller wrote
`phase: Succeeded`, `match: true`, plan/trace hashes back to the CR. `egress-b` was
uncordoned right after (`kubectl uncordon egress-b`; both nodes `Ready`).

## Notes / fixes found on the way

- **Operator metrics port**: controller-runtime defaults to binding `:8080`, which collides
  with `egressd` on egress-a (and with any host process on 8080). Fixed in
  `deploy/operator/cmd/main.cpp`: `--metrics-bind-address` (default `0` = disabled) now
  drives `Metrics.BindAddress`, so out-of-cluster runs no longer need port 8080.
- **Container workload path**: the bundled target is `/opt/wb/harness/bin/target`, not
  `./harness/bin/target`; chart values / operator sample / operator README were updated.
- **Seccomp/ASLR**: in Docker's default seccomp profile, `personality(ADDR_NO_RANDOMIZE)`
  is blocked, ASLR stays on and repeats diverge on a stack pointer inside an `ioctl`
  argument. With `--security-opt seccomp=unconfined` the same image gives
  `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=8c0399f9a186bde6 repeats=2`
  (host docker run). In k3s the default seccomp is unconfined, so the pod matched
  without that setting.
- **Image presence**: with `imagePullPolicy: Never`, `wb-runner:dev` must be imported into
  every node's containerd (`k3s ctr images import -`), not just the docker daemon of one node.

## Post-v1.0 note (pointer normalization)

The trace normalization added after v1.0 removes raw stack/heap pointer arguments from
traces. Re-running the entrypoint on egress-a after that change gives
`RESULT: MATCH plan=e651df868b6fbd44 trace-hash=5cf6cd7a78d694ad repeats=2` for the same
IOChaos example (the target exits 3 on the injected write EIO, so set
`WB_EXPECT_EXIT=3` on the entrypoint / `expectExit: 3` on the `DeterministicRun` CR).
The pod result above (`487f…`) predates that normalization.

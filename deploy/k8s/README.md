# wb on Kubernetes — a deterministic run from a Chaos Mesh experiment

One Helm chart, one Job, no operator and no daemon: the pod compiles a Chaos Mesh
experiment into a `detsim-seed v1` file, runs the workload twice with that seed, and
reports the trace hash and `RESULT: MATCH`.

```text
Chaos Mesh CR (time-indexed)  --wb seed from-chaosmesh-->  detsim-seed v1 (syscall-sequence)
                              --wb run --repeat 2------->  trace hash x2 + RESULT: MATCH
```

The point: a Chaos Mesh experiment injects a fault once; the same experiment compiled to
a seed reproduces the **same trace, bit for bit, every time** — the hash in the pod's
termination message is the proof.

## 1. Build the runner image

x86_64 Linux only (the userspace tracer lane; arm64 determinism is `kernel/arm64`).
Built with FTLC like everything in this repository.

```bash
docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .
```

## 2. Run it

```bash
# install into a namespace without Pod Security Admission enforcement (see §4)
helm install wb-run deploy/k8s/charts/wb-runner \
  --set-file chaos=deploy/k8s/examples/io-fault.yaml \
  --set image.repository=wb-runner --set image.tag=dev --set expectExit=3

kubectl wait --for=condition=complete job/wb-run-wb-runner --timeout=5m
kubectl logs job/wb-run-wb-runner | tail -12

# the verdict without logs
kubectl get pod -l app.kubernetes.io/instance=wb-run \
  -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}{"\n"}'
# RESULT: MATCH plan=e651df868b6fbd44 trace-hash=caf75629bbc2ef12 repeats=2
```

`helm template` (no cluster needed):

```bash
helm template wb-run deploy/k8s/charts/wb-runner \
  --set-file chaos=deploy/k8s/examples/time-chaos.yaml
```

## 3. What the pod does (`entrypoint.sh`)

| step | command | output |
|---|---|---|
| compile | `wb seed from-chaosmesh /chaos/chaos.yaml -o /work/seed.seed` | the seed, its FNV-1a hash and one comment per field that a deterministic run drops |
| run | `wb run --seedfile /work/seed.seed --repeat 2 --cwd /work -- <workload>` | per-repeat trace hash, `diff rep1 vs rep2: MATCH`, `RESULT: MATCH` |
| report | writes `RESULT: … plan=… trace-hash=…` to `/dev/termination-log` | readable via `kubectl get pod … .status.containerStatuses[0].state.terminated.message` |

The bundled workload binary is at `/opt/wb/harness/bin/target` inside the runner image
(use that path in `spec.workload.command`; `/work` is an emptyDir).

For the IOChaos fault example the target exits 3 (write EIO) by design; set
`--set expectExit=3` (and `expectExit: 3` on a `DeterministicRun` CR) so `wb run`
accepts that exit status. Without it a non-zero target exit fails the run.

`RESULT: REFUSED` (exit 2) means the Chaos Mesh experiment named something the seed
cannot express — e.g. `IOChaos action: latency` or `NetworkChaos` partition/duplicate.
It is refused instead of approximated: a field with no exact seed event would otherwise
change what the run models.

### Multi-node clusters

The runner image is built locally and is not published to a registry, so with
`imagePullPolicy: Never` it must be imported into **every node's** containerd (or
loaded on a single node and pinned there). Pin the Job with the chart's
`nodeSelector`:

```bash
helm install wb-run deploy/k8s/charts/wb-runner \
  --set-file chaos=deploy/k8s/examples/io-fault.yaml \
  --set image.repository=wb-runner --set image.tag=dev --set expectExit=3 \
  --set image.pullPolicy=Never \
  --set nodeSelector."kubernetes\.io/hostname"=egress-a
```

With the operator, set `spec.nodeSelector` on the `DeterministicRun` (it is copied
to the Job pod spec); without it, the scheduler can place the pod on a node whose
containerd lacks the image and the pod will fail with `ErrImagePull`.

## 4. Security context — read this before the first `kubectl apply`

| field | why | constraint |
|---|---|---|
| `capabilities.add: [SYS_PTRACE]` | the ptrace tracer attaches to the workload | **not allowed** by the Pod Security Standards `baseline`/`restricted` profiles (baseline lets you add only `AUDIT_WRITE CHOWN DAC_OVERRIDE FOWNER FSETID KILL MKNOD NET_BIND_SERVICE SETFCAP SETGID SETPCAP SETUID SYS_CHROOT`). Install into a namespace with no PSA enforcement label, or exclude this workload |
| `securityContext.privileged: false` | not needed for the userspace lane | — |
| `seccompProfile: {type: Unconfined}` (or no RuntimeDefault) | `wb` disables ASLR for each tracee with `personality(ADDR_NO_RANDOMIZE)`; a seccomp profile that blocks `personality` leaves ASLR on, the trace then contains a raw stack pointer in an `ioctl` argument and the two repeats DIVERGE (verified in Docker: default seccomp → DIVERGED; `--security-opt seccomp=unconfined` → `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=8c0399f9a186bde6 repeats=2`) | Kubernetes' default seccomp is unconfined unless `RuntimeDefault` is enforced; for `docker run` add `--security-opt seccomp=unconfined` |
| kernel lane (KVM) | not part of this chart | needs `/dev/kvm` in the pod → a privileged pod or a device plugin of our own |

The chart has no ClusterRole, no ServiceAccount, no admission hook: the pod talks to
nothing, it only reads the ConfigMap mounted at `/chaos`.

## 5. What works today (seed v1) and what is refused

| Chaos Mesh experiment | compiles to | state |
|---|---|---|
| `NetworkChaos action: loss` | `net.loss at=1 pct=25` | ✅ |
| `NetworkChaos action: delay` (`latency`) | `net.delay at=1 ms=90` | ✅ (`jitter`, `reorder` dropped with a note) |
| `TimeChaos timeOffset` | `clock.jump at=12 ms=9900000` | ✅ (`duration` dropped with a note) |
| `IOChaos action: fault`, `percent: 100` | `disk.errno at=10 errno=5 ops=write,fsync count=0` | ✅ |
| `IOChaos` `percent` ≠ 100, `path` | `disk.errno … pct=50` / `path=<glob>` | ✅ (seed v1.1 `pct=` / `path=`) |
| `IOChaos action: latency` | — | ❌ refused (no disk.delay seed event) |
| `PodChaos` pod-kill / container-kill | `proc.kill at= actor= count= signal=` | ✅ (pod-failure → `proc.pause`) |
| `NetworkChaos` partition / duplicate / corrupt / bandwidth | — | ❌ refused |

Fields that exist in Chaos Mesh but not in the seed are listed by the compiler as
`dropped:` notes in the seed file itself, so a reviewer sees exactly what the run
no longer models.

### `wb.dev/at` — the anchor

Chaos Mesh has no syscall index; its faults start when the controller injects them. A
deterministic run needs the point in the syscall sequence instead:

```yaml
metadata:
  annotations:
    wb.dev/at: "12"     # first active at the 12th syscall of the workload (default 1)
    wb.dev/seed: "1"    # seed number carried into the seed file (default 1)
```

`duration` therefore has no wall-clock meaning here: the compiler notes it and the
fault stays active for the rest of the run (a window end `until=` arrives with seed v1.1).

## 6. Files

```text
deploy/k8s/Dockerfile                    wb-runner image (ubuntu:24.04 + FTLC build)
deploy/k8s/entrypoint.sh                 compile -> run twice -> verdict (pod entrypoint)
deploy/k8s/charts/wb-runner/             Helm chart: ConfigMap (the CR) + Job
deploy/k8s/examples/                     Chaos Mesh experiments that compile today
seed/examples/chaosmesh/                 the same CRs used by harness/tests/sanity.sh
```

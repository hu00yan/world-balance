# Real application pilot — Kubernetes (single-node k3s v1.37.4+k3s1)

Run 2027-01-01 on `egress-b` (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
`wb` built from `main` `8cf9925` with FTLC 0.5.11, k3s `v1.37.4+k3s1`, containerd
`2.3.8-k3s1`, Docker 29.1.3.

Goal: stand up a real Kubernetes control plane, run a Pod through it, and put the
workload in the pod under world-balance with a Chaos Mesh CR compiled to a `detsim-seed`
(fault-injected). **Result: the pod completes with `RESULT: MATCH` twice for the same CR
(plan `e651df868b6fbd44`, trace-hash `8c094843a505bc9c`, repeat 2), and a second
Chaos CR (TimeChaos `clock.jump`) gives `RESULT: MATCH plan=c3e76dbed8698e10
trace-hash=c23f9d1e2a1b5224`.** The Kubernetes components themselves (`kubectl`, k3s)
do **not** run deterministically under the ptrace lane — concrete gaps below.

## Cluster

The egress-a control plane from `docs/k8s-e2e-egress-a.md` was unreachable this run:
`boxd machine exec egress-a` timed out and egress-b's old `k3s agent` logged
`Get "https://127.0.0.1:6444/api/v1/nodes/egress-b" context deadline exceeded`. The stale
agent was stopped and a standalone single-node control plane was started on egress-b:

```sh
sudo -n systemctl stop k3s-agent            # stale agent to egress-a:6444
mkdir -p ~/ks-apps/k3s
setsid nohup sudo -n k3s server --data-dir /home/boxd/ks-apps/k3s/data \
  --disable traefik --disable servicelb \
  --write-kubeconfig /home/boxd/ks-apps/k3s/kubeconfig --write-kubeconfig-mode 644 \
  > /home/boxd/ks-apps/k3s/server.log 2>&1 &
export KUBECONFIG=/home/boxd/ks-apps/k3s/kubeconfig
kubectl get nodes -o wide
```

```text
NAME       STATUS   ROLES           AGE   VERSION        INTERNAL-IP   KERNEL-VERSION
egress-b   Ready    control-plane   17s   v1.37.4+k3s1   10.35.55.243  6.18.0-boxd6 (amd64)
```

## Runner image

```sh
cd ~/ks-apps/wb-src
sudo -n docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .
sudo -n docker save wb-runner:dev | sudo -n k3s ctr images import -
# imported docker.io/library/wb-runner:dev (120 MB)
```

## Run a Pod: Chaos Mesh IOChaos → seed → `wb run --repeat 2` in the pod

`kubectl apply` of a ConfigMap holding `deploy/k8s/examples/io-fault.yaml` (IOChaos
`action: fault`, errno 5, methods write/fsync, percent 100, annotation `wb.dev/at: "10"`)
and a Job (`image: wb-runner:dev`, `imagePullPolicy: Never`, `args:
["/opt/wb/harness/bin/target","transact","data.bin","5"]`, `WB_EXPECT_EXIT=3`, cap
`SYS_PTRACE`). The image entrypoint compiles the CR with `wb seed from-chaosmesh` and runs
`wb run --seedfile … --repeat 2 --cwd /work`.

```sh
kubectl apply -f ~/ks-apps/k8s-job.yaml
kubectl logs job/wb-k8s-run --tail=40
kubectl get pod -l job-name=wb-k8s-run \
  -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}{"\n"}'
```

```text
== wb seed from-chaosmesh /chaos/chaos.yaml
/work/seed.seed hash=e651df868b6fbd44 events=1
# detsim-seed v1 seed=1 hash=e651df868b6fbd44
disk.errno at=10 errno=EIO ops=write,fsync count=0
== wb run --seedfile /work/seed.seed --repeat 2 -- /opt/wb/harness/bin/target transact data.bin 5
seed   1  plan=e651df868b6fbd44  events=1
rep1   exit=3   events=13   hash=8c094843a505bc9c events=13 exit=3
rep2   exit=3   events=13   hash=8c094843a505bc9c events=13 exit=3
diff  rep1 vs rep2: MATCH events=13 hash=8c094843a505bc9c exit_A=3 exit_B=3
RESULT: MATCH
RESULT: MATCH plan=e651df868b6fbd44 trace-hash=8c094843a505bc9c repeats=2
```

The same Job deleted and re-applied (a second pod) reports the identical termination
message `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=8c094843a505bc9c repeats=2`.

Second Chaos CR (TimeChaos, `timeOffset: 2h45m`, `wb.dev/at: "12"`), same flow:

```text
seed   1  plan=c3e76dbed8698e10  events=1
rep1   exit=0   events=39   hash=c23f9d1e2a1b5224 events=39 exit=0
diff  rep1 vs rep2: MATCH events=39 hash=c23f9d1e2a1b5224 exit_A=0 exit_B=0
RESULT: MATCH plan=c3e76dbed8698e10 trace-hash=c23f9d1e2a1b5224 repeats=2
```

## Same seed in the pod without a seedfile — DIVERGED (container gap)

A Job that invokes `wb run --seed 7 --repeat 2 --cwd /work -- .../target transact data.bin 5`
(no Chaos seed) diverges inside the container, on every run, while the identical command
with the identical binaries on the host (outside the container) matches:

```text
pod (k3s and docker run --cap-add SYS_PTRACE, same image):
rep1  events=39 hash=717664d6abae6b64
rep2  events=39 hash=18266525037119bb
DIVERGE event index 8: A: 8|getrandom|len=8 flags=0 data=dd3e5e94a03bf730|1
                       B: 8|getrandom|len=8 flags=0 data=dd3e5e94a03bf730|8
host (~/ks-apps/wb-src/harness/bin/target, same sha256 1b7d33eb…):
rep1=rep2 events=39 hash=18266525037119bb  RESULT: MATCH
```

The kernel's first `getrandom(8)` returned **1** byte inside the container (short read);
the tracer hands back exactly `ret` seeded bytes and records `ret=1`, so the two
repetitions differ at the first seeded source. The Chaos/seedfile pod runs (above) do not
hit the seed-7 string path and matched.

## What did not work — Kubernetes components under the ptrace lane

`kubectl` and `k3s` are Go binaries with a threading runtime and a real network client.
Under `wb run --seed 7 --repeat 2`:

| target | events rep1 / rep2 | first divergence | divergence summary |
|---|---|---|---|
| `kubectl version --client` | 5063 / 4355 | event 16 `mmap\|a0=ptr len=67108864 prot=0 flags=34\|373460828160` vs `70238821416960` | 2845 divergent events; `rt_sigreturn` ×3832, `futex` ×543, `mmap` ×73, `clone` ×8, `epoll_pwait`/`epoll_ctl`, `socketpair`/`recvfrom`, `clock_gettime` ×18 |
| `kubectl get nodes` (KUBECONFIG) | 10892 / 5256 | same `mmap` return-address leak at event 16 | 6849 divergent events; real TLS/socket traffic to the API server |

`wb run --sched` on `kubectl version --client` did not complete within 60 s (the serial
scheduler does not finish a Go runtime's clone/futex/signal mix), so the serial lane is
not a usable workaround here.

## Simulator gaps

| # | gap | surface | evidence |
|---|---|---|---|
| 1 | **Container first `getrandom` short return is trusted.** Inside a container the kernel returns 1 byte for `getrandom(len=8)` on the first repetition; the tracer seeds only `ret` bytes and logs `ret=1` → reps diverge. Host run of the same binary matches. | `getrandom(2)` in containers (k3s pod and `docker run --cap-add SYS_PTRACE`) | pod clean seed-7 run: `8\|getrandom\|…\|1` vs `\|8`, 5 divergent events, hash `717664d6abae6b64` vs `18266525037119bb`; host: MATCH `18266525037119bb` |
| 2 | **`mmap` raw return address is not normalised.** `DET-5` normalises pointer *arguments*; the returned mapping address differs per run (ASLR / allocator layout) and is the first diff on any Go binary. | `mmap` return value (and any syscall returning a pointer) | event 16 in both `kubectl` traces |
| 3 | **Go runtime threads/signals.** 8 `clone`s, 543 `futex`, 3832 `rt_sigreturn`, differing event counts per rep; `--sched` did not finish in 60 s. | `clone`/`futex`/`rt_sig*`, scheduler | counts above; `MISMATCH events_A=5063 events_B=4355` |
| 4 | **Real network sockets have no record/replay.** `kubectl get nodes` talks TLS to the apiserver (`socketpair`/`connect`/`recvfrom`/`epoll_pwait`); the lane only injects `net.loss`/`net.delay`, it does not capture and replay packet contents/order or binder peer state. | `socket`/`connect`/`sendto`/`recvfrom`/`epoll_pwait` | 6849 divergent events; 10892 vs 5256 events |
| 5 | **Kubernetes control plane not traceable as a unit.** `k3s server` is a long-running multi-process Go daemon (apiserver/etcd/scheduler/kubelet/containerd) with listeners and watch streams; the ptrace lane only traces a single target process tree (`--sched` cannot handle its thread/poll/signal mix), so determinism is evidenced at the pod-workload boundary (Chaos → seed → `wb run` in a real pod), not for the control plane itself. | multi-process daemon, long-lived sockets | this run; no attempt to trace `k3s server` beyond the above |
| 6 | Multi-node cluster unavailable this run (`egress-a` control plane unreachable); single-node k3s used. `docs/k8s-e2e-egress-a.md` records the earlier two-node run. | cluster | `egress-a` boxd exec timeouts; old agent's `https://127.0.0.1:6444` deadline exceeded |

Gaps 1–4 are tracer-lane gaps: retry `getrandom` to fill the requested length and treat a
short return as deterministic, normalise pointer-valued return addresses (point 2), and
replay socket streams. Until then, Kubernetes-level determinism lives at the
"Chaos CR → seed → pod workload" seam, which matched here.

## Reproduce

```sh
# on egress-b, with wb built at ~/ks-apps/wb-src (FTLC 0.5.11)
sudo -n systemctl stop k3s-agent
setsid nohup sudo -n k3s server --data-dir /home/boxd/ks-apps/k3s/data \
  --disable traefik --disable servicelb \
  --write-kubeconfig /home/boxd/ks-apps/k3s/kubeconfig --write-kubeconfig-mode 644 \
  > /home/boxd/ks-apps/k3s/server.log 2>&1 &
export KUBECONFIG=/home/boxd/ks-apps/k3s/kubeconfig
cd ~/ks-apps/wb-src && sudo -n docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .
sudo -n docker save wb-runner:dev | sudo -n k3s ctr images import -
kubectl apply -f ~/ks-apps/k8s-job.yaml        # ConfigMap io-fault + Job
kubectl logs job/wb-k8s-run --tail=40
kubectl delete job wb-k8s-run && kubectl apply -f ~/ks-apps/k8s-job.yaml
kubectl apply -f ~/ks-apps/k8s-jobs2.yaml      # TimeChaos Job + clean seed-7 Job
kubectl logs job/wb-k8s-timeloss --tail=8
kubectl logs job/wb-k8s-clean --tail=8         # DIVERGED: getrandom short return in container
```

Job manifests are the ones shown in this run: a ConfigMap with the Chaos CR text
(`io-fault.yaml` / `time-chaos.yaml` from `deploy/k8s/examples/`), a Job with
`image: wb-runner:dev`, `imagePullPolicy: Never`, `securityContext.capabilities.add:
["SYS_PTRACE"]`, env `CHAOS_FILE`, `WB_REPEAT=2`, `WB_EXPECT_EXIT=3`.

## Post-fix note (2027-01-01, tracer fixes)

- The container first-`getrandom` short return is now normalized to the requested length
  (`wb run` ignores the short kernel `ret` and returns/fills the requested buffer size), so the
  clean seed-7 pod run is no longer expected to diverge on ret=1 vs ret=8.
- `mmap`/`brk`/`mremap`/`shmat` pointer returns are normalized to the sentinel
  `4294967296` in the trace.
- Go runtime's `rt_sigreturn`/clone/futex storm and real TLS/socket traffic to the apiserver
  remain out of scope for the ptrace lane (needs a signal/replay layer; not claimed fixed).
- Pod-boundary determinism (Chaos CR → seed → `wb run`) remains validated.

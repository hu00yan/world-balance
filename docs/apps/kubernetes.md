# Real application pilot — Kubernetes (standard kubeadm 3-node cluster)

Run 2027-01-01. Cluster: **kubeadm v1.32.13**, containerd 2.2.1, etcd static-pod control
plane, Flannel VXLAN (10.244.0.0/16), **1 control-plane + 2 workers**:
`egress-a` (control-plane, 10.46.203.232, Ubuntu 24.04.5 / 6.18.0-boxd7),
`egress-b` (worker, 10.35.55.243, Ubuntu 24.04.5 / 6.18.0-boxd6),
`k8s-w3` (worker, 10.35.55.250, KVM VM on egress-b, Ubuntu 24.04.5 cloud image, 2 vCPU/4 GB).

Workload: the repo's `wb-runner:dev` image (`deploy/k8s/Dockerfile`, FTLC-built) runs
`wb run --seedfile … --repeat 2` inside a Pod; the seed is compiled from a Chaos Mesh CR
by `wb seed from-chaosmesh` in the pod entrypoint. **Result: `RESULT: MATCH` on both
workers, with the same plan/trace hash across nodes** for IOChaos (disk EIO) and TimeChaos
(`clock.jump`).

## Cluster build

On egress-a and egress-b (prereqs script): stop k3s (`systemctl stop/disable k3s`),
`swapoff -a`, `br_netfilter`+`overlay`, sysctl `bridge-nf-call-iptables`/`ip_forward`,
containerd `SystemdCgroup = true`, `kubeadm/kubelet/kubectl` v1.32.13 from
`pkgs.k8s.io/core:/stable:/v1.32/deb`, hold packages.

```sh
# egress-a (control plane)
kubeadm init --apiserver-advertise-address=10.46.203.232 \
  --pod-network-cidr=10.244.0.0/16 --cri-socket unix:///run/containerd/containerd.sock \
  --upload-certs --ignore-preflight-errors=SystemVerification
kubectl apply -f kube-flannel.yml    # flannel --iface=eth0, Network 10.244.0.0/16

# egress-b (worker)
kubeadm join 10.46.203.232:6443 --token … --discovery-token-ca-cert-hash sha256:… \
  --cri-socket unix:///run/containerd/containerd.sock \
  --ignore-preflight-errors=SystemVerification
```

`k8s-w3` is a QEMU/KVM Ubuntu 24.04 cloud-image VM on egress-b (2 vCPU, 4 GB, 
`-netdev tap,ifname=tap3` + a user-net NIC for local SSH), provisioned by cloud-init:
containerd `SystemdCgroup=true`, the same k8s apt repo, then `kubeadm join` of
10.35.55.250. egress-b routes `10.35.55.250/32 dev tap3` and NATs the VM
(`ip_forward=1`, `iptables POSTROUTING MASQUERADE -s 10.35.55.250`). egress-a is a
different /16, so apiserver→kubelet traffic to the VM needed an explicit path: a WireGuard
tunnel `wgk8s` (10.199.0.1 ↔ 10.199.0.2, UDP 51899) between egress-a and egress-b plus
`10.35.55.250/32 via 10.199.0.2 dev wgk8s` on egress-a. Without it `kubectl logs` from
egress-a failed with `Get "https://10.35.55.250:10250/containerLogs/…": dial tcp
10.35.55.250:10250: connect: no route to host` even though the Pods had completed (kubelet
only needs outbound 443 to the apiserver).

```text
NAME       STATUS   ROLES           VERSION
egress-a   Ready    control-plane   v1.32.13
egress-b   Ready    <none>          v1.32.13
k8s-w3     Ready    <none>          v1.32.13
```

Image distribution: `wb-runner:dev` was built from `deploy/k8s/Dockerfile` on
egress-a and egress-b and imported with `ctr -n k8s.io images import` on all three nodes;
the VM received the tar over ssh. Jobs use `imagePullPolicy: Never`.

## Determinism runs on the real cluster

Three Jobs from `kubeadm`-managed API server, scheduled by `nodeSelector`:

| Job | node | CR (compiled seed) | plan | trace-hash | verdict |
|---|---|---|---|---|---|
| `wb-io-b` | egress-b | IOChaos fault, errno 5, write+fsync, `wb.dev/at: "10"` → `disk.errno at=10 errno=EIO ops=write,fsync count=0` | `e651df868b6fbd44` | `8c094843a505bc9c` | MATCH (rep1=rep2, exit 3) |
| `wb-io-w3` | k8s-w3 | same CR | `e651df868b6fbd44` | `8c094843a505bc9c` | MATCH (identical hash to egress-b) |
| `wb-time-w3` | k8s-w3 | TimeChaos `timeOffset: 2h45m`, `wb.dev/at: "12"` → `clock.jump at=12 ms=9900000` | `c3e76dbed8698e10` | `c23f9d1e2a1b5224` | MATCH (exit 0) |

Pod logs / termination messages (`kubectl logs job/wb-io-w3`):

```text
== wb seed from-chaosmesh /chaos/chaos.yaml
/work/seed.seed hash=e651df868b6fbd44 events=1
seed   1  plan=e651df868b6fbd44  events=1
rep1   exit=3   events=13   hash=8c094843a505bc9c events=13 exit=3
rep2   exit=3   events=13   hash=8c094843a505bc9c events=13 exit=3
diff  rep1 vs rep2: MATCH events=13 hash=8c094843a505bc9c exit_A=3 exit_B=3
RESULT: MATCH
RESULT: MATCH plan=e651df868b6fbd44 trace-hash=8c094843a505bc9c repeats=2
```

Pods on `egress-b` got 10.244.1.x and on `k8s-w3` 10.244.3.x (Flannel overlay). The
control-plane node is tainted; the deterministic workload runs on both workers. Confirming
that the same CR produces the same seed hash and the same trace hash on two different
nodes is the cluster-level determinism result.

## Standard-Kubernetes pitfalls (etcd real clock, certificates, connections)

1. **etcd and the control plane run on the real wall clock.** etcd logs carry real
   timestamps (`{"level":"info","ts":"2027-01-01T08:40:53.502205Z", … "compact tree
   index" …}`), its lease/TTL/compaction timers and its MVCC revisions depend on them.
   World-balance hooks process clocks (ptrace lane); it does not hook etcd's view of time,
   and etcd runs as a separate static pod.
2. **Certificates are created from the real clock and real randomness.** `kubeadm init`
   minted the CA/apiserver cert with `notBefore=Jan 1 08:10:42 2027 GMT`,
   `notAfter=Jan 1 08:15:42 2028 GMT`; keys come from real `getrandom`. Two `kubeadm init`
   runs cannot produce the same cluster identity, so "same seed → same cluster" does not
   hold for bootstrap; determinism is only claimed for the workload inside a Pod.
3. **apiserver↔kubelet↔etcd traffic is real TLS on real sockets.** The ptrace lane has no
   record/replay for socket streams, so control-plane connections cannot be replayed from a
   seed (`kubectl get nodes` under `wb run`: 10892 vs 5256 events, 6849 divergent events,
   first diff at `mmap` return address).
4. **Go binaries under the ptrace lane diverge immediately** — `kubectl version --client`
   under `wb run --seed 7 --repeat 2` diverges at event 16 `mmap|…|373460828160` vs
   `70238821416960`; 2845 divergent events, `rt_sigreturn` ×3832, `futex` ×543, `clone` ×8,
   `epoll_pwait`, `socketpair`/`recvfrom`. `wb run --sched` on `kubectl version --client`
   did not complete in 60 s. Hooking/recording K8s itself is therefore out of the current
   ptrace lane (concrete gaps: normalise pointer-valued return addresses, Go
   threads/signals, socket replay).
5. **In-container `getrandom` short return** (from the earlier single-node k3s run): a Pod
   that runs `wb run --seed 7` (no seedfile) diverged inside the container because the
   kernel returned 1 byte for the first `getrandom(8)`; the tracer seeds only `ret` bytes
   (`8|getrandom|…|1` vs `|8`, hash `717664d6abae6b64` vs `18266525037119bb`), while the
   same binaries on the host MATCH (`18266525037119bb`). The Chaos-seedfile Jobs are not
   affected and matched.
6. **`kubeadm` preflight needs `--ignore-preflight-errors=SystemVerification`** on the boxd
   kernel (`modprobe: FATAL: Module configs not found in directory
   /lib/modules/6.18.0-boxd6`).
7. **kubeadm join tokens and CA hashes are cluster/real-time state.** Tokens expire (24 h)
   and were re-minted after a rejoin; a duplicate node name is refused
   (`a Node with name "k8s-w3" and status "Ready" already exists`), and a stale
   `/etc/kubernetes/pki/ca.crt` on the VM required `kubeadm reset -f` before joining again.
8. **Each node needs the local image** (`imagePullPolicy: Never`): `kubectl get pods` showed
   pods Pending/ErrImageNeverPull until `ctr -n k8s.io images import` ran on that node.
9. **NATed worker behind another node** breaks apiserver→kubelet (port 10250) and Flannel
   VXLAN (UDP 8472): `kubectl logs`/`kubectl exec` failed with `no route to host` until the
   WireGuard route into 10.35.55.250 existed. Pods still ran because kubelet dials outward.
10. **Flannel pod CIDR mismatch after replacing k3s**: DNS pods initially came up with
    10.42.x addresses from the old k3s CNI; deleting them re-created them under Flannel
    10.244.x. Clean `/etc/cni/net.d`, `cni0`, `flannel.1` before kubeadm.
11. **Image starts** (`wb-runner`) need `SYS_PTRACE`; `kubectl logs` of the pod on the VM
    only worked once the control-plane→VM route existed (item 9).

## Upstream test suite

Kubernetes has no single-process upstream test suite; its e2e/conformance harness is
distributed. `sonobuoy v0.57.3` was started against the 3-node cluster
(`sonobuoy run --mode quick --wait`) — its e2e plugin runs 1 of 6624 specs in quick mode
(`Pods should be submitted and removed`); it was still `running` after ~10 min on this
cluster (e2e pod on k8s-w3, `kubectl logs -c e2e` showing only the ginkgo start line); after ~20 min it was still
at that line and `sonobuoy delete --wait` was run, so
**the conformance suite result is: not completed — no pass/fail numbers**. Reason: the e2e
harness is a multi-process controller+pod suite that talks to the apiserver over TLS over
real sockets (pitfall 3) and cannot itself be wrapped in `wb run`; the wb-wrapped artifact
is the Pod workload above. Smaller cluster checks that did complete: `kubeadm init/join`
(3 nodes Ready), Flannel pods Running, `kubectl logs` / termination messages, all three wb
Jobs `Complete`.

## Simulator gaps (one line each)

| gap | surface | evidence |
|---|---|---|
| container first `getrandom` short return is trusted (seeds only `ret` bytes) | `getrandom(2)` | Pod seed-7 run diverged `…\|1` vs `…\|8`; host MATCH `18266525037119bb` |
| `mmap` (and other pointer) return addresses not normalised | `mmap` return value | event 16 in `kubectl` traces; Go/etcd/K8s binaries |
| Go runtime threads/signals not deterministic; `--sched` does not finish | `clone`/`futex`/`rt_sig*` | 8 clone, 543 futex, 3832 rt_sigreturn, 5063 vs 4355 events |
| socket streams (TLS to apiserver, etcd, kubelet) have no record/replay | `connect`/`sendto`/`recvfrom`/`epoll_pwait` | `kubectl get nodes` 6849 divergent events |
| real clock & randomness in etcd / certificates / kubeadm bootstrap | etcd ts logs, cert dates, tokens | `notBefore=Jan 1 08:10:42 2027 GMT`; etcd `ts":"2027-01-01T08:40:53…"` |
| control plane not traceable as a unit (multi-process static pods) | kube-apiserver/etcd/kubelet | runs as separate processes; ptrace lane single-process-tree |
| multi-node cluster is not seed-reproducible | whole cluster | only the Pod workload (Chaos→seed→`wb run`) matched deterministically |

## Reproduce

```sh
# egress-a (control plane) / egress-b (worker): prep + kubeadm init/join as above
# (see the commands in "Cluster build"; flannel manifest with --iface=eth0 and 10.244.0.0/16)
export KUBECONFIG=/home/boxd/.kube/config
kubectl get nodes                       # 3 Ready
# image on every node: docker build -f deploy/k8s/Dockerfile -t wb-runner:dev . && ctr -n k8s.io images import …
kubectl apply -f k8s-3node-jobs.yaml    # ConfigMaps (IOChaos/TimeChaos) + Jobs pinned to egress-b / k8s-w3
kubectl get pods -o wide
kubectl logs job/wb-io-w3 --tail=4
kubectl get pod -l job-name=wb-io-w3 -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}{"\n"}'
```

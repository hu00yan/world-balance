# cluster/raft — real HashiCorp Raft in two QEMU guests, shared-clock gated

`main.go` is a guest `/init` that links unmodified `github.com/hashicorp/raft
v1.7.2` with **default Raft config** (no timeout overrides) over a TCP relay
between two QEMU TCG guests. It loads the Alpine `vmlinuz-virt` 6.6.134 kernel
modules, brings up virtio-net, bootstraps a 2-node cluster, and applies 20 fixed
`set k<i> <splitmix64(seed,i)>` commands from the leader.

A `governor` goroutine in the guest opens `/dev/ttyS1` (a QEMU chardev socket).
`raft_clock_coord.py` drives both guests against one shared virtual timeline:

1. stop both VMs with QMP;
2. advance a global deadline `D` by `--slice-ms` (20 ms);
3. `cont` both and send `runto base+D` to each governor;
4. as soon as a guest's governor reports its `CLOCK_MONOTONIC` reached the
   deadline, QMP-stop that guest (both waiters run in parallel threads);
5. repeat until both `RAFT_RESULT` lines appear.

So the guest's `clock_gettime` / Go timers see the coordinator's shared virtual
deadline instead of two independently accelerating icount clocks. Observed skew
between the two guests' clocks at slice boundaries: 0.00–3.58 ms.

## Result (Mac QEMU 11.1.2 TCG, seed=7, N=20, `--shift 0 --slice-ms 20`)

| run | node | sets | cmd_hash | log_hash | state_hash |
|---|---|---|---|---|---|
| 0 | 0/1 | 20 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| 1 | 0/1 | 20 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| 2 | 0/1 | 20 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| 3 | 0/1 | 20 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |

4/4 runs, both nodes, identical. Each run completes around 3.7–4.3 s of shared
virtual time and ~10–12 s wall. Without the shared clock (two free-running
guest clocks) the same default config mostly matched but one observed run
diverged with a duplicate `set k0` at term 2→3 leadership churn — the same
clock root cause.

## 3-node cluster + deterministic leader crash (4/4)

`main.go` accepts `nodes=N` and `fault_k=K`; `raft_clock_coord3.py` gates three
QEMU guests against one shared deadline and relays their TCP frames. With
`--fault --fault-k 8`, the bootstrap leader (node 0) prints `FAULT_READY` after
the eighth applied command, calls `r.Shutdown()` on its Raft instance, and the
coordinator QMP-stops that guest. Nodes 1 and 2 keep running gated, elect a new
leader, and finish the remaining commands.

A QEMU process kill was tried first, but it broke gating/election determinism
(clock skew up to ~0.9 s and duplicate/reordered commands across runs). The
in-Raft crash at a fixed applied index keeps the rest of the guest frozen and
the surviving nodes on the shared clock; a deterministic leader crash is the
fault being injected.

Baseline vs fault (seed=7, N=20, `--slice-ms 20 --shift 0`, 4 runs each):

| arm | runs | nodes | cmd_hash | log_hash | state_hash |
|---|---|---|---|---|---|
| no fault | 4/4 | 0/1/2 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| leader crash at k8 | 4/4 | 1/2 | `c3cdd8531dc8cc10` | `3e18adf46668a744` | `1316556740458af0` |

All four runs in each arm matched every surviving node; the fault arm has
different hashes from baseline because the crash changes Raft terms/log and
re-proposes a command after re-election, as expected.

## Run it

```sh
# from the repository root
make cluster-raft-build
make cluster-raft-verify RAFT_RUNS=4   # build, gate 2 guests, 4 runs, compare hashes
make cluster-raft3-verify RAFT_RUNS=4  # 3 guests: 4 no-fault + 4 leader-crash runs
```

The build downloads Alpine `initramfs-virt` into `cluster/.cache/` on first use
and extracts failover, net_failover and virtio_net modules for the guest.

## Files

- `main.go` — Raft guest driver + governor (Go, default Raft config)
- `relay/` — pure-Go TCP Ethernet relay used as QEMU socket netdev switch
- `raft_clock_coord.py` — shared-clock QMP/chardev coordinator for 2 nodes (uses `../scripts/coord_qemu.py` transports)
- `raft_clock_coord3.py` — 3-node coordinator with optional deterministic leader crash
- `build_initrd.sh` — guest initramfs builder
- `go.mod`, `go.sum` — hashicorp/raft v1.7.2

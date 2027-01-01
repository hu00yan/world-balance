# cluster/raft — real HashiCorp Raft in QEMU guests, shared-clock gated

## Hero demo — 3-node Raft, deterministic leader crash, branch rollback (4/4)

Unmodified `github.com/hashicorp/raft v1.7.2` with **default config** runs in
three QEMU TCG guests whose clocks are gated by one shared deadline. Seed 7,
N=20 commands, 20 ms slices; all results reproduced 4/4 runs:

- **No fault baseline (4/4):** nodes 0/1/2 all match
  `cmd_hash=13bf853ff64d96b6 log_hash=9e490feaa16bbdf2 state_hash=a8a2ea79068cdb4e`.
- **Leader crash at k8 (4/4):** nodes 1/2 (survivors) match
  `cmd_hash=4e543caff6c6ff3f log_hash=9bc848d8f8aa111d state_hash=a8a2ea79068cdb4e`.
- **Multiverse branch rollback (4/4):** at `FAULT_READY` (after k8 applied,
  before the crash) all three guests are checkpointed with QMP `savevm cp1`.
  After `loadvm cp1`, branch A continues with the fault skipped and matches the
  no-fault baseline; branch B injects the crash and matches the crash baseline.
  Both branches match in every one of 4 runs.

To inject the fault, node 0 prints `FAULT_READY` after the eighth applied
command and calls `r.Shutdown()`; the coordinator freezes that guest with QMP.
Killing the QEMU process was tried first, but it broke gating and election
determinism (skew up to ~0.9 s and duplicate/reordered commands across runs);
the fault is therefore injected inside the guest at a fixed applied index and
the crashed leader is frozen with QMP.

```sh
make cluster-raft-multiverse RAFT_RUNS=4   # 3 guests, savevm/loadvm, 4 runs
```

Implementation: `raft_clock_branch3.py` snapshots at `FAULT_READY`, replays
branch A/B from the same checkpoint, and compares against the two baselines;
`raft_clock_coord3.py` and `main.go` carry the 3-node/fault protocol. See
`docs/raft-demo.md` for the one-command demo record and narration script.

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
| leader crash at k8 | 4/4 | 1/2 | `4e543caff6c6ff3f` | `9bc848d8f8aa111d` | `a8a2ea79068cdb4e` |

All four runs in each arm matched every surviving node; the fault arm has
different hashes from baseline because the crash changes Raft terms/log and
re-proposes a command after re-election, as expected.

## Run it

```sh
# from the repository root
make cluster-raft-build
make cluster-raft-verify RAFT_RUNS=4   # build, gate 2 guests, 4 runs, compare hashes
make cluster-raft3-verify RAFT_RUNS=4  # 3 guests: 4 no-fault + 4 leader-crash runs
make cluster-raft-multiverse RAFT_RUNS=4  # savevm at FAULT_READY, branch A/B 4 runs
```

The build downloads Alpine `initramfs-virt` into `cluster/.cache/` on first use
and extracts failover, net_failover and virtio_net modules for the guest.

## Files

- `main.go` — Raft guest driver + governor (Go, default Raft config)
- `relay/` — pure-Go TCP Ethernet relay used as QEMU socket netdev switch
- `raft_clock_coord.py` — shared-clock QMP/chardev coordinator for 2 nodes (uses `../scripts/coord_qemu.py` transports)
- `raft_clock_coord3.py` — 3-node coordinator with optional deterministic leader crash
- `raft_clock_branch3.py` — 3-node savevm/loadvm multiverse replay: branch A vs branch B
- `build_initrd.sh` — guest initramfs builder
- `go.mod`, `go.sum` — hashicorp/raft v1.7.2

## Known flake and root cause

`make cluster-raft3-verify` can rarely produce a different `log_hash` on the fault arm
while `cmd_hash` and `state_hash` stay pinned. The saved witness shows the surviving
nodes applying the post-crash commands in **term 4 rather than term 3**: both followers
timed out in the same election and split the vote, so a second election was needed. The
shared-clock coordinator's slice gate can have host-load-dependent skew (up to ~1.6 s
observed versus Raft's default 1 s heartbeat/election and 500 ms leader lease), which lets
one follower run ahead before the other is stopped. The Raft workload itself is not
nondeterministic; tighter gating or CPU pinning of the QEMU guests removes the trigger.

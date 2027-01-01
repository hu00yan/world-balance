# Raft multiverse demo — 3-node, default config, deterministic leader crash

One command runs the flagship determinism demo: three QEMU TCG guests execute
unmodified `github.com/hashicorp/raft v1.7.2` with **default Raft config** (no
timeout overrides), gated by one shared virtual clock. It runs:

1. **no-fault baseline** (4 runs),
2. **leader crash at k8** (4 runs),
3. **multiverse branch replay** (4 runs): at `FAULT_READY` (after the eighth
   command is applied, before the crash) all three guests are checkpointed with
   QMP `savevm cp1`; after `loadvm cp1`, branch A continues with the fault
   skipped and branch B injects the crash.

## Command

```sh
make raft-demo
```

Use `RAFT_RUNS=N` to change the repetition count (default 4). On a machine where
the default kernel is not already cached, pass `WB_KERNEL=/path/to/vmlinuz-virt`.

## Actual output

The last run on Tenghu's MacBook Pro (QEMU 11.1.2 TCG, seed=7, N=20, 20 ms slices,
2027-01-01) finished with:

```text
RAFT DEMO — 3 nodes, unmodified HashiCorp Raft v1.7.2, default config, seed=7, N=20
arm                      runs  nodes  cmd_hash           log_hash           state_hash
no-fault baseline           4  0,1,2  13bf853ff64d96b6   9e490feaa16bbdf2   a8a2ea79068cdb4e
leader crash at k8          4    1,2  4e543caff6c6ff3f   9bc848d8f8aa111d   a8a2ea79068cdb4e
multiverse branch A         4  0,1,2  13bf853ff64d96b6   9e490feaa16bbdf2   a8a2ea79068cdb4e
multiverse branch B         4    1,2  4e543caff6c6ff3f   9bc848d8f8aa111d   a8a2ea79068cdb4e

raft-demo: PASS  wall=337.3s
```

Representative branch progress lines:

```text
BRANCH_SNAPSHOT virtual_ms=2240 wall_s=11.82
BRANCH_ROLLBACK virtual_ms=2500 wall_s=13.38
BRANCH_CRASH_FROZEN id=0 virtual_ms=2520 wall_s=14.38
BRANCH_A 13bf853ff64d96b6 9e490feaa16bbdf2 a8a2ea79068cdb4e
BRANCH_B 4e543caff6c6ff3f 9bc848d8f8aa111d a8a2ea79068cdb4e
BRANCH_RESULT PASS branchA=3 branchB=2
BRANCH_MATRIX PASS
BRANCH_EXPECT PASS
```

## Time

Total wall time was **337.3 s (5 min 37 s)** on the local MacBook Pro, including
building the guests and all 12 cluster runs (4 baseline + 4 crash + 4 multiverse
replays). Individual branch replays took ~11–16 s wall each.

## Why the fault is injected in the guest

An earlier attempt killed the QEMU process directly. That broke shared-clock
gating and election determinism (clock skew up to ~0.9 s and duplicate/reordered
commands across runs). The fault is therefore injected inside the guest at a
fixed applied index — the leader calls `r.Shutdown()` after the eighth command —
and the crashed leader is frozen with QMP. The coordinator also waits until all
nodes have applied the command before taking the checkpoint/crash, so the
surviving nodes replay an identical state.

## Narration (≤60 s)

### 中文

这是我们的招牌 demo：三个 QEMU 虚拟机里跑的是未修改的 HashiCorp Raft，默认配置，不加任何超时参数。协调器让三台 guest 共用同一条虚拟时钟，所以所有定时器都可复现。我们让 leader 在第八条命令之后确定性崩溃，并在崩溃前用 savevm 给三台机器拍快照；loadvm 回滚后，一条分支跳过故障，另一条分支注入故障。四轮结果：无故障分支四次命中同一组 hash，崩溃分支四次命中自己的 hash，两条回滚分支分别精确等于各自的基线。注意，直接杀 QEMU 进程会破坏门控，所以故障是在 guest 内固定 index 注入、再用 QMP 冻结的。一条 make raft-demo 就能重现全部结果。

### English

Here is the flagship demo. Three QEMU guests run unmodified HashiCorp Raft with the default config — no timeout tuning. One coordinator gates all three against a shared virtual clock, so every timer is reproducible. We make the leader crash deterministically after the eighth command, and take a savevm snapshot of all three guests just before the crash. After loadvm, one branch skips the fault and another injects it. Across four runs, the no-fault branch hits the same hash set four times, the crash branch hits its own set four times, and both replayed branches match their baselines exactly. Killing the QEMU process broke gating, so the fault is injected inside the guest at a fixed index and the crashed leader is frozen with QMP. One `make raft-demo` reproduces everything.

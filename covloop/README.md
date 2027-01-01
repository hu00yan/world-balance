> **world-balance layout.** The seed-event loop is now C++23 inside `wb` (`src/wb/cmd_covloop.cpp`;
> `wb covloop`), with `workload/kvd3.cpp` and `seeds/ops.seed`. `src/covloop.cpp` is the older
> DynamoRIO drcov loop (needs DynamoRIO installed — see section 1 below) and `src/analyze.cpp`
> parses its JSON. From the repo root:
>
> ```sh
> make && ./wb build
> ./wb covloop --iters 300 --reps 1 --arms covbh,blind
> ```
>
> Paths in the original sections below (`~/detsim-F/...`, `/home/boxd/...`) map 1:1 to
> this directory layout (`covloop/src`, `covloop/workload`, `covloop/seeds`).

# detsim F — coverage-guided exploration loop

Status (2026-12-31, egress-a): working end-to-end loop with DynamoRIO drcov coverage,
measured against a no-feedback baseline.

## 1. Coverage-signal probe on egress-a (kernel 6.18.0-boxd6)

| signal | result |
|---|---|
| **KCOV** | **not available**: no `/sys/kernel/debug/kcov`, no `kcov` symbols in `/proc/kallsyms`, no `/sys/module/kcov`; the box kernel has CONFIG_KCOV off |
| **FTLC sancov** | **not available**: `ftlc -fsanitize-coverage=trace-pc-guard` -> `ftlc: error: '-fsanitize-coverage=trace-pc-guard' is not supported by FTLC yet` |
| **perf branch stack** | perf not installed; `perf_event_paranoid=2` |
| **QEMU plugin** | no qemu-user; qemu-system TCG plugin path exists but no drcov plugin .so shipped; QEMU user mode would be a second backend |
| **DynamoRIO drcov** | **works** with FTLC static binaries (no clang/sancov needed). Installed at `~/detsim-F/tools/DynamoRIO-Linux-11.92.20811`; `drrun -c .../libdrcov.so -dump_text -- <binary>` writes `drcov.<name>.<pid>.0000.proc.log` with a Module Table + `module[id]: 0xoffset, size` basic-block list; parsed in `src/covloop.cpp` (243 blocks on the initial kvd seed, 97 on the vm seed) |

Caveat found: `drrun -follow_children` on the ptrace-based `tracesample` harness does NOT
instrument the traced child (the child's drcov log is empty). So coverage currently comes
from a workload run under DR directly, not from the detsim ptrace tracer path.

## 2. Loop

`src/covloop.cpp`: seed bytes -> write seed file -> `drrun -c libdrcov.so -dump_text -- target seed`
-> parse blocks for the target module -> if new blocks: append candidate to corpus -> mutate
(havoc: bitflip, set-byte, add-byte, insert, delete, duplicate, splice, truncate, extend)
-> next round. Records per iteration: cumulative block count, new-block count, workload
`RESULT hash=...` behavior hash and whether that behavior is new.

Workloads (FTLC-built; `~/ftlc -O2 -o <bin> workload/<src>.c`):
- `workload/kvd.c` — deterministic key/value store with journal, snapshot, recovery and
  seed-driven disk faults (EIO/ENOSPC/EACCES on write/fsync/rename).
- `workload/vm.c` — 16-op bytecode VM with stack/memory, conditional jumps, checksum gates
  and traps; deep blocks need multi-op sequences.

Arms: `cov` (coverage-guided corpus), `blind` (always mutate initial seed), `mixcand`
(blind + 15% fully random candidates). Same mutation budget and RNG seeds; 5 reps (vm) /
4 reps (kvd).

## 3. Results

### vm (1000 iterations, 5 reps; init seed 97 blocks)

| arm | blocks mean ± sd | distinct behaviors mean |
|---|---|---|
| **cov** | **208.2 ± 2.3** | **268** |
| mixcand | 201.4 ± 3.4 | 125 |
| blind | 187.2 ± 3.8 | 82 |

Trajectory (mean blocks @ iterator):
- blind: 10:126.8 25:149 50:158.8 100:164.4 200:172.8 500:180.6 1000:187.2
- cov:   10:130.2 25:140.6 50:154.6 100:166.2 200:185 500:199.8 1000:208.2
- mixcand: 10:136.8 25:147.2 50:162.2 100:177.2 200:189.6 500:196.8 1000:201.4

cov rep0: 30 of 1001 iterations added new blocks (first: iters 0,1,2,3,8,9,14,18,23,24,25,
27,42,58,70,77,100,105,129,134; last: 299,368,415,810,990), 282 distinct behaviors reached /
1001 iterations (71.8% reproduced an already-seen behavior). blind reproduced 91.6%.

### kvd (2000 iterations, 4 reps; init seed 243 blocks)

| arm | blocks mean ± sd |
|---|---|
| mixcand | 338.8 ± 1.3 |
| cov | 336.2 ± 1.3 |
| blind | 329.8 ± 1.3 |

kvd saturates fast (~340 blocks); the kvd config/op layout is shallow so blind mutation finds
most branches too. No guided advantage on this shape; the vm target shows the expected one.

## 4. Repro

```bash
# on egress-a, home /home/boxd
cd ~/detsim-F
# DR already installed at tools/DynamoRIO-Linux-11.92.20811
# (download: https://github.com/DynamoRIO/dynamorio/releases/download/cronbuild-11.92.20811/DynamoRIO-Linux-11.92.20811.tar.gz)
~/ftlc -O2 -o kvd workload/kvd.c
~/ftlc -O2 -o vm  workload/vm.c
ftlc -O2 -o bin/covloop src/covloop.cpp && bin/covloop --target vm  --iters 1000 --reps 5 --arms cov,blind,mixcand --out results_vm.json
ftlc -O2 -o bin/covloop src/covloop.cpp && bin/covloop --target kvd --iters 2000 --reps 4 --arms cov,blind,mixcand --out r2000.json
covloop/bin/analyze results_vm.json   # kvd json is the older format, see report
```

## 5. What this can / cannot find

Can find now:
- Deep state-machine paths reachable only through specific multi-step input sequences
  (vm: +21 blocks / +3.4x distinct behaviors over blind mutation).
- Error-handling branches of a storage workload under seed-driven disk faults (kvd).

Cannot find now:
- Races, scheduler-order bugs, non-determinism: the seed only mutates one process's input
  bytes. The detsim tracer's fault/schedule plan is not part of the seed, and drcov does
  not attach to the ptrace-traced child; KCOV is unavailable on this kernel.
- Correctness bugs without a new basic block (silent corruption, wrong checksum, lost
  update): coverage rewards only new blocks. Needs a bug oracle (invariant checks) and
  behavior-hash diffing alongside coverage.

Next steps:
1. Move the fault/schedule plan into the seed (tracer `--seed/--disk-errno/--clock-jump/--net-loss`).
2. Make the coverage source follow the traced child (workload-side test harness or a
   deterministic runtime with explicit hooks; or kernel with CONFIG_KCOV).
3. Add invariant/bug oracles and behavior-hash novelty as a second exploration signal.

## 6. Follow-up: plan-seeded loop (tracer fault/schedule in the seed)

`src/covplan.py` + `workload/kvd2.c`: the seed is now a 16-byte **tracer fault/schedule
plan**, mapped onto `tracesample` flags:

| byte | field |
|---|---|
| 0 | disk errno index (0 none, 1 EIO, 2 ENOSPC, 3 EACCES, 4 EPERM, 5 ENXIO, 6 EINTR, 7 EBUSY, 8 EROFS, 9 ENOMEM, 10 EFBIG) |
| 1 | disk_at (seq point; 0 -> fault_at) |
| 2 | disk_ops mask (1 write, 2 fsync, 4 open, 8 read; 0 -> 15) |
| 3 | clock_jump_ms * 4 |
| 4 | clock_jump_at |
| 5 | net_loss_pct (mod 101) |
| 6 | net_delay_ms / 16 |
| 7 | fault_at |
| 8..15 | tracesample --seed (u64) |

The traced child is `kvd2` (fixed workload seed `ops.seed` = 16 ops: put x4, fsync,
overwrite, gets, scan, del, verify, recover, compact, get). Coverage follows the traced
child now: `kvd2` carries explicit `COV(id)` sites at its branch arms and prints
`COV id:count,...` on stdout (fd 1 is never disk-fault-injected by the tracer). This is
site coverage (37 ids reachable), not DynamoRIO BB coverage — drcov cannot see the
ptrace-traced child (follow_children gives an empty child log), and KCOV is off.

Oracle + behavior hash: `kvd2` checks an atomicity invariant (a syscall failure must not
change committed state; a nested `recover` failure after clearing the table does) and
prints `INVARIANT non_atomic_failure ...`; the loop also records the workload's
`RESULT hash` as a behavior signal. Arm `covbh` accepts a seed on new coverage OR new
behavior hash; `cov` on new coverage only; `blind` never grows the corpus.

### Result (2000 iterations x 5 reps, same budget/RNG seeds)

| arm | coverage ids (all reps) | distinct behaviors mean | corpus mean |
|---|---|---|---|
| cov | 37 (37,37,37,37,37) | 11.0 | 5.2 |
| covbh | 37 | 12.4 | 13.6 |
| blind | 33 (33,33,33,33,33) | 2.0 | 1.0 |

Trajectory (mean ids @ iter):
- blind: 10:29.4 25:31.2 50:31.2 100:33 200:33 500:33 1000:33 2000:33
- cov: 10:26.4 25:28.2 50:32 100:32.4 200:35.2 500:35.8 1000:36.4 2000:37
- covbh: 10:26.4 25:28.2 50:32 100:32.2 200:35 500:36.8 1000:37 2000:37

Oracle: invariant violation found in every rep (first at iter 1-128 on blind, 2-128 on cov); example violating plan `010a0f00000000010101010101000101` (EIO @ seq 10 on ops mask 15). The oracle bug is a real non-atomic failure in kvd2: `do_put` updates the table before the journal write, so an injected EIO leaves the table ahead of the journal; `do_recover` likewise clears the table before its read can fail.

Reading: on the fault-plan seed the guided loop covers more sites (37 vs 33, consistent in 5/5 reps) and ~5.5x more distinct behaviors, but blind reaches its 33 faster (29.4 vs 26.4 at iter 10) — the flat part of the plan space is easy.

## 7. Final: four-invariant oracle + covbh as the main signal

`workload/kvd3.c` (replaces kvd2 for the plan loop, `covplan.py` now points at kvd3):
1. **atomicity** — an op that returns rc < 0 must not change the committed table state.
2. **durability** — after a successful fsync, replaying the on-disk journal must equal the committed memory state.
3. **recovery_consistency** — after a successful recover, replaying the disk journal must produce the same table.
4. **monotonicity** — the in-memory journal length never shrinks except on a successful compact or recover (internal journal-full compaction exempted).

Reachability scan (`src/scan_inv.py`, 600 random fault plans, disk_at restricted to 1..25):
`atomicity` 135/600, `durability` 37/600; `recovery_consistency` and `monotonicity` implemented
but no plan in this sample triggered them (guards, not proven unreachable).
`workload/ops2.seed` (368-byte op sequence that fills the journal) exists for exercising
the journal-full/compact paths.

Main signal = **new coverage OR new behavior** (`covbh`), compared against blind on the
fault/schedule-plan seed (2000 iters x 5 reps):

| arm | coverage ids | distinct behaviors mean |
|---|---|---|
| covbh | 38 (38 in all 5 reps) | 13.0 (12,11,14,13,15) |
| blind | 33 (33 in all 5 reps) | 2.0 |

covbh corpus mean 14.2; first oracle hit: covbh at iter 2-128, blind at 1-79 (atomicity
in every rep).

### Conclusion on guidance vs blind (recorded)
- If the goal is shallow bugs that a single field mutation reaches (this oracle bug is one),
  **blind mutation is enough — it is actually faster** (reaches 33 ids at iter ~25-100; covbh
  only gets there after the corpus accepts useful beams).
- Coverage guidance earns its keep when the goal is to dig deeper: covbh finds 38 vs 33 ids
  (consistent 5/5 reps) and ~6.5x distinct behaviors, and the guided corpus keeps 12-16 seeds
  vs 1. On this workload the gap is real but modest because the plan space is shallow.

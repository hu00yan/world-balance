# H2 — unified first-class seed format (detsim-seed v1)

Status (2026-12-31, egress-a): implemented end-to-end. One text event list is now the
seed for the ptrace tracer (`tracesample --seedfile`), lane A's in-process effect table
(`dt_open_seed` / `dt_seed_take`), and lane F's exploration loop (`covplan.py`); it is
hashable, diffable, and mutable at the event level. Verified by the harness self-check
15/15 (was 11/11) and a rerun of lane F's 2000-iter experiment.

## 1. The format

Line-oriented, one event per line, `key=value` tokens in any order:

```
# detsim-seed v1 seed=1
clock.jump at=7 ms=5000                 # virtual clock jumps once when trace seq >= at
disk.errno at=10 errno=EIO ops=write,fsync count=1   # ops bits/names: write 1 fsync 2 open 4 read 8; count 0 = unlimited
net.loss   at=1  pct=25                 # active from seq >= at (last matching event wins)
net.delay  at=1  ms=5                   # active from seq >= at
sched.pick at=3  actor=2                # serial scheduler: at decision point 3 run tracee #2
effect.rand at=4 value=deadbeef         # lane-A effect table response (tracer ignores it)
```

* **Canonical form**: `seed=<n>\n` + canonical lines (normalized numbers, fixed key order)
  sorted by `(at, line)`; hash = FNV-1a 64. `python3 harness/src/detsim_seed.py hash FILE`
  prints the same hex the C code writes into the trace header.
* **Trace binding**: every trace starts with
  `# detsim-trace v1 seed=<n> plan=<16-hex> lane=<ptrace|inproc|seccomp_notif>`;
  fired plan events appear as un-hashed `# seed-event <canonical line>` lines. So a trace
  names the exact seed that produced it, and unchanged `# hash=` lines keep old diffs valid.
* **Backward compatibility**: the old flags (`--disk-errno`, `--net-loss`, `--net-delay`,
  `--clock-jump`, `--fault-at`) are converted into equivalent events inside
  `tracesample`/`snapbranch`; sanity test 7 shows a seed file and the equivalent legacy
  flags produce a `MATCH` trace, and the original 11 sanity checks still pass unchanged.
* **Python twin**: `harness/src/detsim_seed.py` (parse / canonical / hash / diff / mutate /
  legacy 16-byte `frombytes`) is what lane F imports; C and Python hashes are checked equal
  in sanity 7 and 7c.

## 2. What consumes it

| consumer | how |
|---|---|
| ptrace tracer `tracesample` | `--seedfile PLAN` (or legacy flags); faults/clock/net/disk come from the event list; `snapbranch --seedfile` adds `--branch-fault` on top of a plan |
| serial scheduler (new) | a plan containing `sched.pick` (or `--sched`) switches to one-tracee-at-a-time execution: at each completed syscall the next tracee is chosen by the plan (or round-robin); trace lines record deterministic **tracee ordinals** instead of pids; futex waiters whose word still matches are parked until the word changes (50 ms watchdog for other blocking syscalls) |
| lane A `detsim_trace.h` | `dt_open_seed(trace, seedfile)` + `dt_seed_take(t, "sched.pick"/"clock.jump"/"effect.*")`; the same canonical hash lands in the trace header; `demo_laneA ... <seedfile>` consumes the table |
| lane F `covplan.py` | seeds are `detsim_seed.Seed` objects; mutation is event-level (edit field, add/remove/duplicate/retarget event, change op/actor); writes `plan.seed`, runs `tracesample --seedfile`, saves the violating seed file to `run_plan/seeds/` |
| diffs | `tracediff a.trace b.trace` for runs, `detsim_seed.py diff a.seed b.seed` for seeds (multiset +/- canonical lines) |

## 3. Measured

### Harness sanity (egress-a, `sanity-last.log`)
15/15 PASS: the original 11 plus

```
PASS 7. seed file: hash C==Python (f5ec4006991fe821), same seed file -> MATCH, == legacy flags
PASS 7b. seed mutate+diff: + disk.errno at=10 count=1 errno=22 ops=15
PASS 7c. laneA seed table: plan=1fee1847135af415 matches Python hash, sched.pick consumed (3 events)
PASS 8. sched.pick plan: 3/3 identical traces, interleaving LOG ABABABABABAB counter=12 vs RR LOG AAAAAABBBBBB counter=12
```

### Deterministic scheduling (`workload/sched2.c`, two threads on a mutex + `sched_yield`)
* `tests/seeds/sched_interleave.seed` (hold main through both `pthread_create`s, then
  alternate actors 2/3): `LOG ABABABABABAB`, trace hash identical 3/3 runs
  (`HASH 74c6559ef1f55c65 events=30`).
* Default round-robin (`--sched`, no picks): `LOG AAAAAABBBBBB`, `HASH 8763b7612d6dc297`.
* Before serial mode, `--follow` traces differed on every run (clone/getpid/gettid/futex
  tid values in the trace); those returns are now recorded as tracee ordinals in serial
  mode, which is what makes the trace hash reproducible.

### Lane F on the seed format (2000 iters x 5 reps, `iters=2000`, `covbh` vs `blind`)

| arm | coverage ids | corpus mean | distinct behaviors mean | oracle hit (first iter) |
|---|---|---|---|---|
| covbh | 38 (38 x5) | 119.2 | 117.6 | 2..46 (all reps) |
| blind | 38 (38 x5) | 1 | 26.4 | 3..41 (all reps) |

Init seed = legacy-equivalent empty event list `seed=0x0101010101010101` (hash
5095a5745dece7e9, 24 cov ids). `covbh` collects ~118 distinct seeds vs 1 for blind and
~4.5x distinct behaviors. Compared with the old byte-plan run (covbh 38 / 13 behaviors,
blind 33 / 2 behaviors): the event-level mutation space is larger, so blind now also
reaches 38 ids; guidance still pays on behavior/corpus diversity. Violating seed example
saved in `run_plan/seeds/viol_covbh_repN.seed` on egress-a.

## 4. Repro (egress-a)

```bash
# harness lives at ~/detsim-H2/harness (handoff copy in handoffs/detsim/H2/harness)
cd ~/detsim-H2/harness && make -j4 && bash tests/sanity.sh
python3 src/detsim_seed.py hash tests/seeds/fault.seed
./bin/tracesample --trace /tmp/a.trace --seedfile tests/seeds/fault.seed -- \
    ./bin/target transact /tmp/data.bin 5
./bin/tracesample --trace /tmp/b.trace --seed 1 --disk-errno EIO@10,15 \
    --clock-jump 5000@1 -- ./bin/target transact /tmp/data.bin 5
./bin/tracediff /tmp/a.trace /tmp/b.trace            # MATCH
./bin/tracesample --trace /tmp/s.trace --seedfile tests/seeds/sched_interleave.seed -- ./bin/sched2
./bin/demo_laneA /tmp/la.trace 7 10 tests/seeds/lanea.seed

cd ~/detsim-F && python3 src/covplan.py --iters 2000 --reps 5 --arms covbh,blind \
    --out results_seed.json                         # DETSIM_HARNESS defaults to ~/detsim-H2/harness
```

## 5. Limits / next

* The serial scheduler is cooperative: only `futex` wait (value-checked) is parked
  precisely; any other syscall that blocks in the kernel is parked by a 50 ms watchdog,
  after which two tracees can run concurrently (order is then kernel-scheduled again).
  That path was not exercised by `sched2` (all futex waits are value-checked).
* pid-like syscall *arguments* (e.g. `tgkill` targets) are not normalized in serial traces;
  returns of pid/tid-valued syscalls (`clone`, `gettid`, `getpid`) and the futex wait value
  are. Any workload that passes pids as arguments will need the same ordinal mapping.
* `effect.*` events are parsed and hashed by the tracer and ignored; only lane A consumes
  them. No network-facing effect (send payload mutation) exists in the format yet.
* Lane F's old `~/detsim-F/harness` is an outdated copy; `covplan.py` now resolves the
  harness via `DETSIM_HARNESS` (default `~/detsim-H2/harness`). Sync the new harness into
  `~/detsim-harness` when the other lanes pick it up.

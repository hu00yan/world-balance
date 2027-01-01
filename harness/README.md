# detsim acceptance harness

The shared measuring stick for the two Antithesis-OSS P0 lanes (A: in-process deterministic
simulator, B: native Linux process determinism shell). Small, self-contained, runs on the
egress-a box, compiled with **FTLC only** (no gcc/clang anywhere).

What it gives you:

| piece | binary / header | what it does |
|---|---|---|
| 1. trace recorder | `bin/tracesample` (+ `src/detsim_trace.h` for in-process lane A) | records every syscall decision (name, args digest, buffer data digest, return) into a per-run sequence with an FNV-1a hash; virtualizes clock/getrandom/nanosleep so two same-seed runs are comparable |
| 1b. first divergence | `bin/tracediff` | compares two traces (either lane) and reports the first differing event ; exit 0 = identical, 1 = diverged |
| 2. snapshot branch compare | `bin/snapbranch` | checkpoint at event N → restore (deterministic replay to N) → run two branches (A: clean, B: with a fault); checks prefix determinism, suffix equality with the uninterrupted path, fault-branch divergence, and branch reproducibility |
| 3. fault trio | flags on `tracesample` / `snapbranch` | net loss (`--net-loss PCT`), net delay (`--net-delay MS`), clock jump (`--clock-jump MS@SEQ`), disk errno (`--disk-errno EIO@SEQ[,OPS]`) |
| 4. speed | `bin/speedbench` | same fixed workload (`bin/target bench file N`) run native vs simulated vs seccomp-fast; prints ms, ops/s, slowdown, events/op, tracer µs/event |
| 4b. fast path / eBPF status | `bin/fasttrace`, `ebpf/` | seccomp user-notif recorder (same trace format, 2.2× faster than ptrace); eBPF syscall tracing is blocked on this kernel — see `ebpf/README.md` |
| 5. self check | `tests/sanity.sh` | runs all of the above end to end |

Format of a trace (one event per line, `tracediff` consumes it):

```
# detsim-trace v1 seed=<seed>
<seq>|<syscall>|<detail incl. arg/data digests>[ FAULT=<fault>]|<return>
# hash=<fnv1a64 over every event line> events=<n> exit=<code>
```

(With `--follow`, a `<pid>` field is inserted after `seq`; the interleaving of traced
processes is then not comparable by hash — use `tracediff --ignore-pid` for observation.)

## Build and run (egress-a)

```bash
# from Tenghu's Mac (workspace copy lives at ~/.capy/artifacts/captain-captain/handoffs/detsim/harness)
boxd machine cp -r ~/.capy/artifacts/captain-captain/handoffs/detsim/harness egress-a:detsim-harness
boxd machine exec egress-a -- bash -lc 'cd ~/detsim-harness && make -j4 && bash tests/sanity.sh'
```
(on this box the binary is `~/ftlc`; Makefile defaults `FTLC ?= $(HOME)/ftlc`. Retry `boxd`
calls on `tls handshake eof`.)

### One line per lane

**Lane A — in-process simulator (madsim/turmoil style).** Include `src/detsim_trace.h`, log
each decision with `dt_event(t, "sim.xxx", "k=v...")`, use `dt_rand(t)` as your only RNG,
then out-of-process diff with the same tool lane B uses:

```bash
./bin/demo_laneA /tmp/a.trace 7 && ./bin/demo_laneA /tmp/b.trace 7 && ./bin/tracediff /tmp/a.trace /tmp/b.trace
```

**Lane B — native binary under ptrace (unmodified binary, static or dynamic).**

```bash
./bin/tracesample --trace /tmp/a.trace --seed 7 -- ./bin/target transact /tmp/d.bin 5 && \
./bin/tracesample --trace /tmp/b.trace --seed 7 -- ./bin/target transact /tmp/d.bin 5 && \
./bin/tracediff /tmp/a.trace /tmp/b.trace
```
This prints `MATCH events=39 hash=...` when deterministic. Change `--seed` and it reports
the first divergence (e.g. `event 8: getrandom ...`).

## Using the pieces

### 1. trace recorder (`tracesample`)

```
tracesample --trace out.trace [--seed N] [--no-virtclock] [--follow] [--max-events N]
            [--net-loss PCT] [--net-delay MS] [--clock-jump MS[@SEQ]]
            [--disk-errno NAME[@SEQ[,OPS]]] [--fault-at SEQ] [--quiet] -- cmd args...
```

* Prints `HASH <hex> events=<n> exit=<code>`; exits with the child's exit code.
* `--no-virtclock` records the real values (no virtual time / no seeded getrandom); useful to
  see real syscalls of a program, not for reproducibility.
* Child runs with ASLR off (`personality(ADDR_NO_RANDOMIZE)`), and vDSO
  `clock_gettime/gettimeofday/time` are patched in the child to issue the real syscall so
  they can be virtualized (same trick as rr).
* Virtual clock: starts at 1700000000.000000000, advances `--seed`-independent 1 ms per
  clock read; virtual `getrandom` bytes come from a seed-derived PRNG; `nanosleep` /
  `clock_nanosleep` / `pause` return immediately (`FAULT=virt_sleep`).
* What lands in `<detail>`: path for open/openat/execve, data digest for write/pwrite, read
  buffer digest at exit, sockaddr digest for connect/bind/sendto, payload digest for
  sendto, returned timespec for clock_gettime, RNG bytes digest for getrandom, args digest
  for everything else (all 6 raw args for generic syscalls).
* `--follow` also traces fork/vfork/clone children (PIDs included in trace).

### 1b. first divergence (`tracediff`)

```
tracediff [--first] [--ignore-pid] a.trace b.trace
```
Prints `MATCH events=N hash=...` (exit 0) or `DIVERGE event index i ... A: <line> B: <line>`
plus `MISMATCH divergent_events=...` (exit 1). `--first` stops on the first divergence (this
is what you put in an acceptance log).

### 2. snapshot branch compare (`snapbranch`)

```
snapbranch --at N [--branch-fault SPEC] [--seed S] [--keep DIR] -- cmd args...
SPEC: net-loss:PCT | disk-errno:NAME[:OPS] | clock-jump:MS
```
Checkpoint/restore is implemented as **deterministic replay to event N** (the state at N is
reproduced because clock/RNG/ASLR are pinned by seed). It runs:

1. baseline (no fault),
2. branch A — replay to N, continue clean: prefix [1..N-1] and suffix [N..] must match baseline,
3. branch B — replay to N, inject `SPEC` from N on: must diverge from baseline after N,
4. branch B again: identical trace (reproducible).

Exit 0 only if all four pass. Example run (checkpoint after 8 syscalls, inject `EIO` on the
next pwrite):

```
$ ./bin/snapbranch --at 8 --branch-fault disk-errno:EIO -- ./bin/target transact /tmp/d.bin 3
PASS 1. replay-prefix  : events 1..7 identical (baseline vs branch A)
PASS 2. restored-branch: events 8..27 identical to uninterrupted path (exit 0 vs 0)
PASS 3. fault-branch   : 17 events differ from baseline after checkpoint (disk-errno:EIO:fault took effect)
PASS 4. reproducibility : branch B run twice identical (hash c7b16169c5116641)
OK snapbranch at=8 dir=/tmp/snapbranch.xxxx events=27 (baseline hash 29df9c04d051bc5b)
```
Keeps baseline/branchA/branchB traces in `--keep DIR` (or a temp dir printed).

### 3. fault injection

Gate every fault with `--fault-at SEQ` (default 1 = from start). Disk faults never hit fd 0-2.

```bash
# disk errno (ops mask: 1=write/pwrite 2=fsync/fdatasync 4=open/openat 8=read/pread, default 15)
./bin/tracesample --trace /tmp/disk.trace --disk-errno EIO -- ./bin/target transact /tmp/d.bin 2
#   -> target prints disk_err:open, exit 3, trace line: 3|openat|... FAULT=disk_errno|-5
# network loss (deterministic PRNG % seed; sends pretend success, recvs return -EAGAIN)
./bin/tracesample --trace /tmp/net.trace --net-loss 100 -- ./bin/target transact /tmp/d.bin 2
#   -> recvfrom ... FAULT=net_loss|-11, target exit 4
# network delay (advances the VIRTUAL clock by ms per socket call, no wall sleep)
./bin/tracesample --trace /tmp/delay.trace --net-delay 10 -- ./bin/target transact /tmp/d.bin 2
#   -> 4 socket calls each record FAULT=net_delay advance_ns=10000000
# clock jump (virtual clock jumps once at/after SEQ)
./bin/tracesample --trace /tmp/clk.trace --clock-jump 5000@1 -- ./bin/target transact /tmp/d.bin 2
#   -> 7|clock_gettime|clk=0 ts=1700000005.000000000|0
```

### 4. speed measurement (`speedbench`)

```bash
./bin/speedbench --ops 1000 --target ./bin/target --work /tmp [--json]
```
Measured on egress-a (sanity run, 1000 ops, 6 syscalls/op): native ≈ 0.004 s (≈ 269k ops/s),
simulated ≈ 0.25 s (≈ 3.95k ops/s) → **~68x slowdown, ~42 µs per traced event** (ptrace
stop round-trip). Same workload, same binary, only the tracer differs.

### 4b. fast path (`fasttrace`) and the eBPF question

`bin/fasttrace` records the same trace format via a seccomp user-notification filter
(`SECCOMP_RET_USER_NOTIF`) instead of per-syscall ptrace stops; it virtualizes clock and
getrandom by answering the notification directly, and patches the vDSO once at exec.

```bash
./bin/fasttrace --trace /tmp/f.trace --seed 1 -- ./bin/target transact /tmp/d.bin 5
./bin/speedbench --ops 2000 --target ./bin/target --work /tmp
```

Measured on egress-a with the same 2000-op workload: native 274 845 ops/s (3.6 µs/op),
ptrace 3 844 ops/s (260 µs/op), seccomp user-notif 8 478 ops/s (118 µs/op) → **2.2×
faster than ptrace, still 32× slower than native** (the notification round-trip is ~20 µs
per syscall). Same seed produces the same result checksum and deterministic trace as
ptrace; `ret` is `NA` for continued syscalls, and fault injection stays on the ptrace path.

**eBPF syscall tracing is not possible on the boxd VMs**: `6.18.0-boxd6` only enables
networking BPF program types — `KPROBE`, `TRACEPOINT`, `PERF_EVENT`, `RAW_TRACEPOINT`,
`TRACING`, `LSM`, `SYSCALL` all fail `BPF_PROG_LOAD` with EINVAL; there is no tracefs, no
BTF, and no kprobe/perf tracepoint PMU. `bin/bpf_probe` (run with sudo) reproduces the
probe; captured output and details are in `ebpf/README.md` + `ebpf/probe-output.txt`.

### 5. unified seed format (`detsim-seed v1`)

The fault/schedule/clock plan is a first-class text seed: one event per line, consumed by
the tracer (`--seedfile`), by lane A's effect table (`dt_open_seed` + `dt_seed_take`), and
by lane F's exploration loop (`detsim_seed.py` parse/mutate/diff).

```
# detsim-seed v1 seed=1
clock.jump at=7 ms=5000            # virtual clock jumps once when seq >= at
disk.errno at=10 errno=EIO ops=write,fsync count=1   # ops: write 1 fsync 2 open 4 read 8; count 0 = unlimited
net.loss   at=1  pct=25            # active from seq >= at (last matching event wins)
net.delay  at=1  ms=5
sched.pick at=3  actor=2           # serial scheduler: at schedule decision point 3 run tracee #2
effect.rand at=4 value=deadbeef    # lane-A effect table response (ignored by the tracer)
```

* **Canonical form / hash**: `seed=<n>\n` + canonical event lines sorted by `(at, line)`,
  FNV-1a 64 (`python3 src/detsim_seed.py hash FILE`). Every trace header records
  `# detsim-trace v1 seed=<n> plan=<hash> lane=<ptrace|inproc|seccomp_notif>`, so a trace
  points back to the exact seed; fired events are written as un-hashed
  `# seed-event <canonical line>` notes.
* **Reproduce**: `tracesample --trace out.trace --seedfile plan.seed -- cmd ...`; same seed
  file gives the same trace hash, and `tracediff a.trace b.trace` prints the first event
  where two seeds diverge.
* **Diff / mutate**: `src/detsim_seed.py` (Python twin of the C parser) gives
  `show`, `hash`, `diff a.seed b.seed`, `mutate a.seed --rng N --out b.seed` (event-level
  mutation: edit fields, add/remove/duplicate/retarget events), `frombytes HEX` (legacy
  16-byte covplan seed -> text seed).
* **Legacy flags** (`--disk-errno`, `--net-loss`, `--net-delay`, `--clock-jump`,
  `--fault-at`) still work and are converted to the equivalent plan events, so old scripts
  and traces are unchanged (verified in sanity test 7).
* **Schedule decisions**: `sched.pick` events switch the tracer to a serial deterministic
  scheduler (`--sched` turns it on without an explicit pick): only one tracee runs at a
  time; at every completed syscall the next tracee is chosen by the plan (or round-robin
  when no pick matches). Trace lines record the deterministic **tracee ordinal** (1 = root,
  then creation order) instead of the kernel pid, so multi-threaded traces hash-reproduce.
  A futex waiter whose word still matches is parked (not resumed) until the word changes;
  a tracee blocked in another syscall is parked by a 50 ms watchdog. `workload/sched2.c`
  exercises it: plan `tests/seeds/sched_interleave.seed` gives `LOG ABABABABABAB`, default
  round-robin gives `LOG AAAAAABBBBBB`, 3/3 runs identical.

### 6. sanity check

```bash
cd ~/detsim-harness && make -j4 && bash tests/sanity.sh
```
Latest run (egress-a, 2026-12-31): **15/15 PASS** — the original 11 (trace determinism,
snapbranch 4/4, fault trio, speed JSON, lane A API, fasttrace parity, fork follow) plus
7 (seed file: C hash == Python hash, same seed file -> MATCH, equals legacy flags),
7b (seed mutate/diff), 7c (lane A seed table), 8 (sched.pick serial scheduler 3/3
identical, interleaving changes with the plan). Output lives in `sanity-last.log`.

## Notes / limits (measured, not assumed)

* **No LD_PRELOAD shim**: FTLC only emits static executables (`-shared` is refused:
  "FTLC does not support shared libraries"), so all interception is ptrace-based. That also
  means static binaries, Rust/Go/FTLC binaries, and anything that bypasses libc are traced
  the same way.
* `ptrace` under FTLC works via raw `syscall(101, ...)`; glibc's multiarch headers are not
  used (they clash with FTLC's libc).
* Traced memory is read/written with `process_vm_readv/writev`; the vDSO page (r-x) uses
  `PTRACE_POKEDATA` fallback for the 8-byte trampoline patch.
* Single-threaded programs are deterministic by construction. Multi-threaded interleavings
  become deterministic only under the serial scheduler (a seed with `sched.pick` events or
  `--sched`); without it, `--follow` order is kernel-scheduled and only good for observation.
  Under the serial scheduler the trace records tracee ordinals, not pids.
* Network faulting covers `sendto/sendmsg/recvfrom/recvmsg` at the syscall level (packet-level
  TCP loss/partition is the lane's job; this gives the minimal drop/delay primitive).
* Snapshot branch compare is replay-based (state at N is reproduced by seed), not a
  copied-memory fork image; equivalent for deterministic targets and needs no CRIU.

## Files

```
Makefile                 FTLC-only build (default FTLC=~/ftlc)
src/detsim.h             engine config + prototypes
src/detsim_ptrace.c      ptrace engine: tracer, virtual clock/vDSO patch, getrandom seed,
                         faults, follow mode
src/syscalls_table.inc   x86_64 syscall number->name table (from asm/unistd_64.h)
src/tracesample.c        CLI: record/add faults
src/tracediff.c          compare two traces, report first divergence
src/snapbranch.c         snapshot / branch / compare
src/speedbench.c         native vs simulated throughput
src/detsim_trace.h       in-process trace/seed API for lane A (dt_open_seed / dt_seed_take)
src/detsim_seed.py       Python twin of the seed format: parse/canonical/hash/diff/mutate
tests/seeds/*.seed       example seed files (fault, sched, sched_interleave, lanea)
workload/sched2.c        two-thread contention workload for the serial scheduler
src/fasttrace.c          seccomp user-notif recorder (same trace format, faster than ptrace)
ebpf/probe_bpf.c         eBPF tracing capability probe (run as root)
ebpf/README.md           why eBPF syscall tracing is blocked on boxd + fast-path numbers
ebpf/probe-output.txt    captured probe output
workload/target.c        deterministic test workload (file+clock+getrandom+UDP socketpair)
tests/demo_laneA.c       lane A API demo (in-process simulator trace)
tests/sanity.sh          end-to-end self check
```

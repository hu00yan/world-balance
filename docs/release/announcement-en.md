# world-balance (alias: haschwalth) — announcement draft

**Same seed, same trace. When it breaks, replay the one event that broke it.**

world-balance is the productized result of the detsim experiments: a determinism testing
toolkit for Linux binaries. It chains deterministic regression, fault injection with an
invariant oracle, and coverage-guided fault-plan exploration into one CLI — and carries the
measured numbers for every piece. It is a **single C++23 binary built by FTLC** (CLI, seed
parser, coverage loop and oracle library); only the kernel-ABI layers (ptrace, raw
BPF/struct_ops, BPF bytecode) remain C-style headers.

## What it does

- **Deterministic regression.** `wb run --seed 7 -- ./your-binary args` traces a binary
  under a seeded ptrace tracer, twice, and diffs the syscall traces. Match → `MATCH`;
  mismatch → the first diverging event (`tracediff`). Each repetition runs in a fresh
  working directory, so a target using relative paths starts from clean state.
- **detsim-seed v1, one seed format everywhere.** A text event list (clock jump, disk
  errno, net loss/delay, scheduler picks) with canonical form, FNV-1a hash, diff and
  event-level mutation. The trace header records the plan hash that produced it. The C
  and Python parsers hash identically.
- **Fault injection + invariant oracle library.** `oracle/src/inv.hpp` gives five reusable
  state invariants (atomicity, durability, recovery_consistency, monotonicity,
  idempotence); a workload plugs in four callbacks and gets `INVARIANT <kind>` lines plus
  one `INVSTAT` summary. Each of five injected bug classes is caught by its own
  invariant; the clean workload fires zero over 100 random fault plans.
- **Coverage-guided fault-plan loop.** `wb covloop` mutates seed events and keeps what
  adds coverage or behavior-hash novelty (`covbh`). Measured 38 coverage ids vs 33 for
  blind, ~6.5× distinct behaviors; every rep found a violating seed, saved as a replayable
  `.seed` file.
- **Snapshot + time travel (single vCPU).** Two patches for QEMU 8.2.2
  (`replay_can_snapshot()` true in PLAY mode; `kvmvapic` skips TAPR reporting under
  replay) make mid-run `savevm`/`loadvm` work: measured `H_record == H0 == H1 == H2`.
- **QEMU device determinism.** Timers (TSC/HPET/acpi_pm) are 2/2 identical with icount;
  block needs a `blkreplay` wrapper, network needs `filter-replay`, serial/keyboard are
  automatic under rr. **Trap:** `-icount shift=10,sleep=off` + `rr=record` silently drops
  all async external input (net 0/3, serial 0 bytes, keyboard 0 events) — use `shift=auto`
  or `sleep=on` with input devices.
- **Near-native KVM determinism.** With a patched 6.12.99 guest kernel (vDSO→syscall,
  seeded RNG, raw-tracepoint clock, a syscall-boundary `time()` hook, sleep-skip, sched_ext
  FIFO) and `mitigations=off pti=off`, the full deterministic stack runs at **0.62× host
  native** (light stack 0.39×) vs ptrace 46.5–52.4× and seccomp 23.4–26.9×. The old
  expensive `fmod_ret ktime_get_real_seconds` (+0.70 µs/op) is replaced by an fmod_ret on
  `__x64_sys_time` at the syscall boundary. The layer boundary (we take over time / random /
  scheduling / interrupt timers / external IO order; every other syscall, filesystem,
  network stack and process lifecycle is forwarded untouched to the real kernel; memory
  ordering stays hardware, handled by single-vCPU serialisation) is in `speed/LAYERS.md`;
  launch template `qemu/kvm-deterministic-guest.sh`.
- **Kernel layer (manual recipes).** vDSO/timekeeping patch makes glibc binaries read the
  virtual clock (two independent boots byte-identical); eBPF raw tracepoints rewrite
  `clock_gettime`/`getrandom` on stock Ubuntu 6.8 (+46–55% per syscall); A3 makes the
  kernel's own RNG seed-driven and **faster** than the CRNG (−24% per syscall, −90% on
  kernel `get_random_bytes`); E2 loads a sched_ext FIFO struct_ops scheduler with raw
  `bpf()` + hand-written BPF bytecode (no clang, no libbpf).
- **Formal model.** A Lean 4 model (zero `sorry`, only `propext`/`Quot.sound`) proves
  same-seed determinism, suspend/resume composability, rollback without leaks, and fork
  branch independence, with two bug witnesses showing the theorems are not vacuous.

## Numbers

| item | measured |
|---|---|
| harness self-check | 15/15 PASS |
| tracer overhead | ~68× native (~42 µs/event); seccomp user-notif 2.2× faster than ptrace (still 32× native) |
| oracle detection | m0 atomicity 40/150 plans; m1 durability 129/150; m2 recovery 108/150; m3 monotonicity 23/150; m4 idempotence 108/150; clean logq 0/100 |
| covloop | covbh 38 ids vs blind 33; ~6.5× distinct behaviors; oracle hit 5/5 reps |
| QEMU determinism | 5/5 byte-identical guest time; icount costs only 1.0–1.1× plain TCG (shift=10 is the ~20× trap) |
| snapshot | patched QEMU 8.2.2: record == 3 branches |
| speed | KVM + patched guest kernel, full stack 0.62× host native (light 0.39×); ptrace 46.5–52.4×; seccomp 23.4–26.9× |

## Limits (honest)

- **No SMP determinism**: QEMU record/replay refuses `smp>1`; the ptrace serial scheduler
  is cooperative (precise only for value-checked futex waits, 50 ms watchdog otherwise).
- **No userspace memory snapshot**: `snapbranch` is deterministic replay to event N, not a
  COW fork; no snapshot tree/multiverse UI yet. VM-level snapshots exist but need a patched
  single-vCPU QEMU 8.2.2.
- **vDSO clock reads need a kernel patch**; eBPF has no vDSO hook.
- **A3 does not intercept RDRAND/RDSEED**; boot with `nokaslr random.trust_cpu=off`.
- **Coverage in the traced path is site-level** (38 explicit `COV(id)` sites), not
  basic-block: KCOV is off in the box kernel and DynamoRIO cannot see the ptrace child.
- **Network faulting is syscall-boundary only** (drop/delay), not a packet-level TCP model.
- **CI runs userspace only**: kernel patches, sched_ext, QEMU/KVM and DynamoRIO need
  their own machines.

## How to use

```sh
# install into your repo (vendors the tool + agent skill + CI template)
./wb install --into /path/to/your/repo --with-skill --with-ci

# first run: doctor + build with FTLC
cd /path/to/your/repo && ./tools/world-balance/wb doctor --build

# deterministic regression
./tools/world-balance/wb run --seed 7 -- ./your-binary args

# fault injection + invariant oracle
./tools/world-balance/wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./tools/world-balance/wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed \
    --seedfile .wb/fault.seed --expect atomicity

# coverage loop
./tools/world-balance/wb covloop --iters 300 --reps 1 --arms covbh,blind
```

Agent-facing steps, prerequisites, failure triage and exit-code contracts live in
`skills/world-balance/SKILL.md`; the CI template is `ci/world-balance.yml`; the clean-room
run transcript is `docs/verification.md`.
Repository: https://github.com/hu00yan/world-balance (private for now).

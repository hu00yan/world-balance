---
name: world-balance
description: Install and use world-balance to make a Linux program's runs reproducible — deterministic regression (same seed twice, compare syscall traces), fault injection with an invariant oracle, and a coverage-guided fault-plan loop. Use when you need to reproduce a flaky bug deterministically, verify a repo is deterministic in CI, or fuzz fault handling.
---

# world-balance (wb) — agent workflow

World-balance gives you three things for a Linux program:

1. **deterministic regression** — run a binary under a seeded tracer twice, compare the
   syscall traces (`wb run`). Same seed must mean same trace.
2. **fault injection + invariant oracle** — inject disk/clock/network/scheduler faults from
   a seed file at an exact syscall sequence point and check state invariants (`wb oracle`).
3. **coverage-guided exploration** — mutate seed files, keep the ones that add coverage or
   behavior, save violating seeds (`wb covloop`).

All instructions below are tested on Linux x86_64. Seed tooling alone (`wb seed …`) works
on any OS. **arm64 (Apple Silicon)** is supported through the kernel-level route
(`kernel/arm64/`, self-built Linux 6.12.99 under QEMU `-M virt -accel hvf`; same seed →
same hash 100/100) — the userspace ptrace tracer itself stays x86_64-only. See
`docs/arm64-port.md` (x86→arm64 difference table) and Step 5 below.

## 60 seconds — watch it work first

On a Linux x86_64 box with `make` and FTLC:

```sh
cd /path/to/world-balance
./demo.sh      # build + doctor -> same seed twice -> inject a fault -> oracle -> covloop
```

Exit 0 means every step passed — the last lines are `RESULT: MATCH`, `RESULT: PASS …` and
`demo: OK in Ns` (1 s on egress-a). The verbatim output is at the top of the README
(`docs/quickstart-transcript.txt`); re-record it with `docs/record-quickstart.sh`.

## Prerequisites

- Linux x86_64 machine (the tracer uses ptrace and x86_64 syscall numbers). On arm64
  hosts `wb` still builds and the seed/oracle/covloop CLI works, but deterministic runs go
  through `kernel/arm64/` (Step 5) — `wb doctor` reports `platform FAIL` there by design.
- `make` (no python needed: `wb`, the seed parser, the coverage loop and the scan are one
  C++23 binary built with FTLC).
- **FTLC** compiler (Tenghu's projects build with FTLC only; no gcc/clang). Check with
  `command -v ftlc || ls ~/ftlc`. If missing, install the release binary:
  ```sh
  VER=$(curl -fsSL https://rysana.com/ftlc/latest.txt | tr -d '\r\n')
  curl -fsSL -o "$HOME/ftlc" "https://rysana.com/ftlc/releases/$VER/ftlc-x64-linux"
  chmod +x "$HOME/ftlc" && "$HOME/ftlc" --version
  ```
  (If you are on the crew's Mac with a Linux container / egress box, the box already has
  `~/ftlc`.)
- ptrace must be permitted for your user (`/proc/sys/kernel/yama/ptrace_scope` 0 or 1; child
  tracing works with the default 1). `wb doctor` verifies this with a real trace.

## Step 0 — put world-balance into your repo

If you have the world-balance checkout locally (build it once with FTLC first):

```sh
cd /path/to/world-balance
make                                    # builds the C++23 wb binary (FTLC only)
./wb install --into /path/to/your/repo --with-skill --with-ci
```

This copies the whole tool to `your-repo/tools/world-balance/`, builds it with FTLC (so
`tools/world-balance/wb` exists right away), installs the skill at
`your-repo/.agents/skills/world-balance/SKILL.md`, and the CI template at
`your-repo/.github/workflows/world-balance.yml`. If you cloned world-balance instead, build
it with `make -C tools/world-balance` first (FTLC is the only compiler).

Or clone it directly (repo is `hu00yan/world-balance`, private):

```sh
git clone https://github.com/hu00yan/world-balance /path/to/your/repo/tools/world-balance
make -C /path/to/your/repo/tools/world-balance        # FTLC build -> tools/world-balance/wb
```

From now on, inside your repo:

```sh
cd /path/to/your/repo
./tools/world-balance/wb doctor --build
```

Expected last line: `doctor: READY — run wb run ...`. `--build` compiles the harness,
oracle and covloop workloads with FTLC (first build ~30 s).

**If doctor fails:**
- `platform FAIL` → you are not on Linux x86_64; the userspace tracer cannot run here (seed
  tooling can). On arm64 use the kernel route in Step 5 (`docs/arm64-port.md`).
- `ftlc WARN/FAIL` → set `FTLC=/path/to/ftlc` or on `PATH`.
- `harness binaries FAIL` → run `wb build` and look at the compiler output.
- `ptrace trace self-test FAIL` with `DIVERGE` → the tracer runs but two identical runs
  differed; re-run `wb doctor` once — if it persists, check `/proc/sys/kernel/yama/ptrace_scope`
  and retry as root.

## Step 1 — deterministic regression (same seed twice, compare traces)

Pick a deterministic binary in your repo (a CLI tool, a test harness, a converter). It must
not depend on real time (the tracer virtualises `clock_gettime`/`gettimeofday`/`time` and
`getrandom(2)`, and advances the virtual clock by the requested duration on `nanosleep` /
`clock_nanosleep` so TTL expiry works without real waiting), and must start from the same
initial state each run — `wb run` gives each repetition a **fresh working directory**, so
use relative paths for the files the program creates. `gettid`/`getpid` returns are logged
as deterministic tracee ordinals in all modes; for multithreaded targets add `--sched`
(deterministic serial scheduler + follow) — if a divergent trace contains `clone`, `wb run`
prints a hint to retry with `--sched`.

```sh
cd /path/to/your/repo
./tools/world-balance/wb run --seed 7 -- ./build/your-binary --input test.dat
```

Expected output:

```
seed   7  plan=5095a5745dece7e9  events=0
outdir .../.wb/runs/run-YYYYMMDD-HHMMSS-XXXXXX
rep1  exit=0   events=39   hash=... events=39 exit=0
rep2  exit=0   events=39   hash=... events=39 exit=0
diff  rep1 vs rep2: MATCH events=39 hash=...
RESULT: MATCH
```

Exit code 0 = deterministic. Exit code 1 = divergence; the output prints the first
differing event (`DIVERGE event index i ... A: <line> B: <line>`).

**If it diverges, look at:**
- `outdir/rep1.trace` vs `outdir/rep2.trace` around the reported event index — the event
  name and detail tell you what changed.
- `open/openat` path differences → you passed an absolute path; use relative paths inside
  the fresh cwd.
- `getrandom`/`clock_gettime` should never diverge (seeded). If they do, check you are not
  passing `--no-virtclock`.
- Reads of `/dev/urandom` are plain file reads and are **not** seeded — the program must use
  `getrandom(2)`.
- `clone`/threads: the tracer records interleavings but does not control them; a
  multithreaded target will usually diverge (use `wb run --seedfile` with `sched.pick`
  events or accept that this is the known SMP gap).
- Different host environment (env vars, `pwd`, hostname, `/proc`) leaking into the trace:
  set the env explicitly, run from the fresh cwd.

Inspect a difference:

```sh
./tools/world-balance/wb diff run1.trace run2.trace --first
```

Runtime: ~42 µs per traced syscall (ptrace); keep regression targets small.

## Step 2 — fault injection + invariant oracle

A seed file injects faults at a syscall sequence point. Create one with the CLI (no need to
remember grammar):

```sh
./tools/world-balance/wb seed new --seed 1 \
  --disk-errno EIO@10,15,count=1 --clock-jump 5000@1 --out .wb/fault.seed
./tools/world-balance/wb seed show .wb/fault.seed      # canonical form + hash
```

Run it against the bundled oracle-attached workloads (kvd2i = known-buggy KV store mutants
`m0..m4`, `logq` = clean):

```sh
# m0 has the original atomicity bug: EIO at seq 10 must fire `atomicity`
./tools/world-balance/wb oracle --bin tools/world-balance/oracle/bin/kvd2i_m0 \
  --ops tools/world-balance/oracle/seeds/ops.seed \
  --seedfile .wb/fault.seed --expect atomicity
```

Expected: `INVSTAT checks ...`, `fires atomicity=...`, `RESULT: PASS — expected
invariant(s) fired: atomicity`. Exit 0 = the invariant fired as expected (exit 3 = it did
not). To show the clean workload is quiet:

```sh
./tools/world-balance/wb oracle --bin tools/world-balance/oracle/bin/logq \
  --ops tools/world-balance/oracle/seeds/lq.seed --seed 1 \
  --forbid atomicity,durability,recovery_consistency,monotonicity,idempotence
```

**Attach the oracle to your own C++ workload** (FTLC-compiled, one .cpp + `inv.cpp`):

1. Copy `tools/world-balance/oracle/src/inv.hpp` and `inv.cpp` next to your code (or
   `#include` them by path).
2. Fill the callback struct and instrument operations:

```cpp
#include "inv.hpp"
static uint32_t my_sig(void *ctx)         { return state_signature(ctx); }
static uint32_t my_durable(void *ctx)     { return replay_journal(ctx); } /* INV_UNREADABLE on read error */
static size_t   my_size(void *ctx)        { return journal_len(ctx); }
static int      my_recover(void *ctx)     { return do_recover(ctx); }

int main(void) {
    inv_env env = { .ctx = &st, .sig = my_sig, .durable_sig = my_durable,
                    .size = my_size, .recover = my_recover };
    inv_init(&env);
    ...
    inv_op_begin("put", OP_PUT); rc = do_put(...); inv_op_end(rc, 0);
    inv_fsync_done(rc);          /* after a successful fsync */
    inv_recover_done(rc);        /* after a successful recover */
    inv_summary();               /* prints INVSTAT ... */
}
```

3. Build with FTLC: `ftlc -std=gnu++23 -O2 -o your-workload your_workload.cpp .../oracle/src/inv.cpp`
4. Run under a seed:
   ```sh
   ./tools/world-balance/wb oracle --bin ./your-workload --ops your_input.seed \
     --seedfile .wb/fault.seed --expect atomicity
   ```

The five invariants: `atomicity` (failed op must not change committed state), `durability`
(after fsync, replayed durable log == committed state), `recovery_consistency` (after
recover, replay == state), `monotonicity` (journal length never shrinks except on
compact/recover), `idempotence` (second recover changes nothing).

**For a binary that does not link `inv.cpp`** use the lightweight assertions (no code
changes in the target):

```sh
./tools/world-balance/wb oracle --bin ./build/your-bench --args selftest \
  --expect-exit 0 --expect-output "selftest OK (errors=0)"
# or put the rules in a file:
printf 'expect-exit 0\nexpect-output selftest OK\nforbid-output FAIL\n' > .wb/invariants.conf
./tools/world-balance/wb oracle --bin ./build/your-bench --args selftest --invariants .wb/invariants.conf
```

**Custom invariants in a linked workload**: after `inv_init(&env)` register up to 16 named
callbacks (`inv_register("name", fn, ctx)`) and report from them with
`inv_report("name", ok, detail)`; `inv_summary()` runs them automatically and prints
`INVARIANT <name> …` on failure and includes `name=…` in `INVSTAT`, so
`wb oracle --expect/--forbid <name>` works for them like the built-ins.

**If it fails, look at:**
- `ERROR no oracle output` → your binary is not linked with `inv.c` or does not call
  `inv_summary()` (or use `--expect-exit`/`--expect-output` above).
- `RESULT: FAIL — expected invariant(s) did not fire` → try another seed:
  `wb seed new --seed 1 --disk-errno EIO@10,15 --out .wb/fault.seed`, or run without
  `--expect` to see which invariants fire, or scan many random plans:
  `./tools/world-balance/wb scan --bin ./your-workload --ops your_input.seed --n 150 --rng 7 --out scan.json`.
- `INVARIANT <kind> ...` lines in `--print-output` name the operation and key.

## Step 3 — coverage loop

```sh
./tools/world-balance/wb covloop --iters 300 --reps 1 --arms covbh,blind
```

It prints per-rep lines like:

```
[seed] rep=0 arm=covbh  cov= 38 corpus= 16 behaviors=  13 viol=yes@2 time=4.2s
[seed] rep=0 arm=blind  cov= 33 corpus=  1 behaviors=   2 viol=yes@1 time=3.8s
```

and writes `tools/world-balance/covloop/results_seed.json`. The initial seed is checked for
determinism first (two runs must agree, otherwise the loop aborts). Violating seeds are saved
to `covloop/run_plan/seeds/viol_<arm>_rep<N>.seed` — replay one with:

```sh
./tools/world-balance/wb oracle --bin tools/world-balance/covloop/bin/kvd3 \
  --ops tools/world-balance/covloop/seeds/ops.seed \
  --seedfile tools/world-balance/covloop/run_plan/seeds/viol_covbh_rep0.seed
```

To point the loop at your own workload, it must print `COV id:count,...` on stdout, a
`RESULT hash=<16hex> used=<n> violations=<n>` line, and (optionally) `INVARIANT <kind>`
lines — see `covloop/workload/kvd3.cpp` for the pattern. Then:
`wb covloop --target ./your-bin --ops your-input.seed --iters 300 --reps 1`.

**If it fails, look at:**
- `target printed no COV line (cov=0)` (exit 3) → the target is not instrumented with COV
  sites; covloop will not report success on an unmeasured target. Use the lightweight
  oracle (`--expect-exit`/`--expect-output`) instead.
- `cannot run .../tracesample` → run `wb build`.
- `non-deterministic run on same seed` assertion → the target itself is not deterministic
  under the tracer (Step 1 will tell you why).
- `cov=0` → your target never prints a `COV ...` line.

## Step 4 — CI

`wb install --into REPO --with-ci` (or copy `ci/world-balance.yml` manually) adds a GitHub
Actions workflow that:

1. downloads FTLC (checksum-verified),
2. builds the C++23 wb binary + harness + workloads (`make -C tools/world-balance all`) and
   runs `wb doctor --build`,
3. runs `wb run --seed 7 -- <target>` (deterministic regression),
4. runs `wb oracle ... --expect atomicity` and a clean `--forbid` check,
5. runs a short `wb covloop --iters 100 --reps 1`.

Edit the template's `WB_BUILD` / `WB_RUN` env values to build and invoke **your** project's
target (the workflow refuses to pass while the placeholders are still there, so a green run
always tested your binary). CI can only run the userspace part; kernel patches,
eBPF/sched_ext and QEMU/KVM boot tests stay out of hosted CI (see README). The template
installs FTLC for either `x86_64` or `aarch64` and gates the x86_64-only tracer steps with
`if: runner.arch == 'X64'`; the repo's own `formal.yml` also has an `arm64` job that builds
`wb` with `ftlc-a64-linux` and smoke-tests the seed CLI.

## Step 4.5 — formal gate (Lean 4, runs in CI)

The repo ships machine-checked proofs for three things: the deterministic effect semantics
(`formal/Detsim.lean`: same-seed determinism, suspend/resume, rollback without leaks,
fork-branch independence), the **detsim-seed v1 parser/canonicaliser/FNV-1a hash**
(`formal/Seed.lean`, proved equal to the Python twin), and the **five oracle invariants**
(`formal/Oracle.lean`, each checker proved iff its invariant + a firing witness per mutant).
Run the whole gate with:

```sh
make formal                    # = cd formal && bash verify.sh
```

It fails on any ``sorryAx``, false witness, or Lean↔Python hash/canonical mismatch
(`diff_seed_hash: 199 agree, 0 mismatch` on the current corpus). The dedicated workflow is
`.github/workflows/formal.yml` (installs elan, the pinned toolchain, runs `verify.sh`).
The invariant ↔ `inv.cpp` mapping is `docs/oracle-invariants.md`.

## Step 5 — advanced (kernel-level determinism, manual)

These need a box with QEMU/KVM and a Linux 6.12.99 tree; they are documented recipes, not
one-command installs:
- `tools/world-balance/kernel/laneA/README.md` — vDSO/timekeeping patch + eBPF raw
  tracepoint loader + **E2 FTLC-only sched_ext struct_ops loader** (`scxraw.c`).
- `tools/world-balance/kernel/a3/README.md` — kernel deterministic RNG patch.
- `tools/world-balance/kernel/ebpf/README.md` — what stock kernels allow.
- `tools/world-balance/qemu/b2/README.md` — deterministic QEMU TCG config
  (`-icount shift=0,sleep=off,align=off`).
- `tools/world-balance/qemu/snapshot-time-travel.md` — patched QEMU 8.2.2 `savevm`/`loadvm`
  mid-run branching (single vCPU; `loadvm` after QMP `stop`).
- `tools/world-balance/qemu/b/qemu-8.2.2-detsim-b.patch` — the two QEMU patches.
- `tools/world-balance/qemu/devices.md` — device determinism (timers/block/net/serial/kbd)
  and the `sleep=off` + `rr=record` input-drop trap.
- `tools/world-balance/formal/README.md` — Lean 4 model, seed/hash + oracle invariant proofs,
  `make formal` (`lake build` + axiom audit + witnesses + differential).
- `tools/world-balance/kernel/arm64/README.md` — **arm64** deterministic kernel route
  (Linux 6.12.99 built for arm64, QEMU `-M virt -accel hvf` on Apple Silicon): build
  recipe, initramfs (`build_initrd.sh`), run
  `./run.sh <seed> <mask> <scx> [rng] [smp] [mode] [wl]`
  (e.g. `./run.sh 1 13 1 1 1 0 workload` → `ccaf76fe843c8580` on 100/100 runs, same hash as
  x86; `./run.sh 1 13 1 1 4 2 workload_mt` → seeded sched_ext on 4 vCPUs, 100/100).
  Needs `ftlc-a64-linux` for `workload.c` / `workload_mt.c` / `detsim_eff_arm64.c`,
  clang-18 only for the BPF objects; plain FIFO needs `-smp 1`, SMP uses `detsched2.bpf.c`.
  Parity table (x86 ↔ arm64, measured): `tools/world-balance/docs/arm64-parity.md`;
  port/difference table: `tools/world-balance/docs/arm64-port.md`.
- `tools/world-balance/docs/ebpfos-5level.md` — eBPFOS 7.1.8 `copy_table+0x8f` crash:
  5-level paging (LA57) bug in `ptview.c`; boot with `no5lvl` or apply
  `tools/world-balance/kernel/ebpfos/ptview-5level.patch`. Unblocks the per-netns
  apache-fastpath (17.36–17.67× native, p99 6.61 → 0.141 ms).

## Command cheat sheet

| command | does |
|---|---|
| `wb doctor [--build] [--json]` | check machine, FTLC, binaries, kernel caps; self-test a real trace |
| `wb build [--ftlc PATH]` | build harness + oracle + covloop workloads with FTLC |
| `wb seed new --seed N [--disk-errno …] [--clock-jump …] [--net-loss …] [--net-delay …] [--sched-pick …]` | create a seed file |
| `wb seed show/hash/check/diff/mutate FILE` | inspect / validate / mutate seeds |
| `wb run [--seed N \| --seedfile F] [--repeat K] [--cwd DIR] [--fresh-cwd] [--expect-exit N] [--trace-dir DIR] [--sched] -- CMD…` | run CMD K times under the tracer, compare traces (`--sched` = deterministic serial scheduler for multithreaded targets); unique outdir per invocation, `--fresh-cwd` gives each repetition a fresh cwd; non-zero target exit fails unless `--expect-exit N` declares it |
| `wb diff A B [--first] [--ignore-pid]` | first divergence between two traces |
| `wb oracle --bin BIN --ops FILE [--seedfile F] [--expect K] [--forbid K] [--print-output] [--args "…"] [--expect-exit N] [--expect-output TEXT] [--invariants FILE]` | run under a fault plan in a fresh working directory each invocation and report invariants (or lightweight output/exit assertions for targets without `inv.cpp`) |
| `wb scan --bin BIN [--ops FILE] [--n N] [--rng N] [--out FILE]` | random fault-plan scan, tallies invariant hits |
| `wb covloop [--iters N] [--reps N] [--arms covbh,blind] [--target BIN] [--ops FILE]` | coverage-guided seed loop |
| `wb install --into REPO [--with-skill] [--with-ci] [--force]` | vendor into another repo |

## Exact output contract (for scripts)

- `wb run`: exit 0 = MATCH, 1 = DIVERGED or unexpected target exit, 2 = setup error. Last line `RESULT: MATCH|DIVERGED|FAILED…`; pass `--expect-exit N` for targets that intentionally exit non-zero.
- `wb oracle --expect K`: exit 0 = K fired, 3 = K did not fire, 2 = oracle missing.
- `wb oracle --forbid K`: exit 0 = K did not fire, 3 = K fired.
- `wb doctor`: exit 0 = READY, 1 = NOT READY.

# Pilot: world-balance on pcache-proto (2027-01-01) — findings and fixes

Real pilot: `hu00yan/pcache-proto` (`5e1be5c`, multithreaded FTLC C++ prefix-cache engine with
its own selftest/visguard) on egress-a (8 vCPU x86_64, FTLC 0.4.22). Full pilot report (Captain artifacts):
`~/.capy/artifacts/captain-captain/reports/wb-pilot-pcache-proto.md`.

The pilot found 9 gaps. The first four (highest impact) are fixed here and re-measured on the
same repo; the platform limit is documented below.

## Before → after on pcache-proto

| check | before (pilot, `b6c975b`) | after |
|---|---|---|
| `wb run --seed 7 -- build/pcache-bench selftest` | both reps exit 1, `fail: ttl expiry left 6` (nanosleep skipped, virtual clock never advanced; TTL never expired) | exit 0, `selftest OK (errors=0)` — virtual clock advances by the requested sleep duration |
| `wb run --sched --seed 7 -- build/pcache-bench selftest` | — | **MATCH** 6476 events hash `caf096f5174f8f05` |
| `wb run --seed 7 -- build/pcache-bench queryscale` | 200,022 events, 1 diff (`gettid` returned the real TID) | gettid/getpid/pid-like returns virtualised to tracee ordinals by default (see note below on `/tmp` state) |
| `wb run --sched --seed 7 -- build/pcache-bench visguard` | 332 events, 53 diffs (uncontrolled thread interleaving) | **MATCH** 4542 events hash `b29a253a8770e040` |
| `wb oracle` on `pcache-bench` (no `inv.cpp` hooks) | `ERROR no oracle output` — only the 5 built-in invariants | **PASS** with lightweight assertions `--expect-exit 0 --expect-output "selftest OK (errors=0)"` (or `--invariants FILE`) |
| `wb oracle` on `kvd2i_m0` / `logq` | PASS | PASS (unchanged) |
| `wb covloop --target build/pcache-bench` | silent `cov=0`, exit 0 | fails with a clear message and exit 3 ("target printed no COV lines"), points at the lightweight oracle |

Note: `wb run` without `--sched` on `queryscale` can still diverge on the target's own
absolute `/tmp/pcache-data` state carried between repetitions (pilot gap 9, not changed here);
the `gettid` difference reported by the pilot is gone (the tracer now logs deterministic
tracee ordinals for `gettid`/`getpid`/`clone` returns in every mode, not only serial mode).

## What changed in world-balance

1. **PID/TID virtualization is the default** (`harness/src/detsim_ptrace.c`): every tracee
   gets a stable 1-based ordinal when it is added; `gettid`/`getpid`/`getppid`/`clone`
   return values are recorded as that ordinal in all modes (untraced clone children get a
   deterministic synthetic id). Previously only serial mode did this, so any glibc
   multithreaded program diverged within the first few events.
2. **Virtual clock advances on sleep** (`nanosleep`, `clock_nanosleep`, absolute and
   relative): the sleep is still skipped (returns 0 immediately) but `virt_ns` advances by
   the requested duration (or to the `TIMER_ABSTIME` deadline). TTL expiry logic now works
   under the virtual clock; the trace detail records `advance_ns=…`.
3. **Extensible oracle**:
   - `wb oracle` lightweight assertions for targets that do not link `oracle/src/inv.cpp`:
     `--expect-exit N`, `--forbid-exit N`, `--expect-output TEXT`, `--forbid-output TEXT`,
     `--args "…"` (custom target arguments), and `--invariants FILE` with one rule per line
     (`expect-exit 0`, `expect-output selftest OK`, `forbid-output errors=1`, …).
   - Library custom invariants (`oracle/src/inv.hpp`): `inv_register(name, fn, ctx)` /
     `inv_report(name, ok, detail)` / `inv_run_custom()` — up to 16 named callbacks beyond
     the five built-ins; failures print `INVARIANT <name> …` and `INVSTAT` includes them, so
     `wb oracle --expect/--forbid <name>` works for custom invariants too.
4. **covloop and CI refuse to pass silently**:
   - `wb covloop` now exits 3 when the target prints no `COV` line (`cov=0`) instead of
     reporting success with nothing measured.
   - `wb run` gains `--sched` (passes `--sched` to the tracer: deterministic serial
     scheduler + follow, for multithreaded targets) and prints a hint to retry with
     `--sched` when a divergent trace contains `clone`.
   - `ci/world-balance.yml` (installed by `wb install --with-ci`) has `WB_BUILD` / `WB_RUN`
     env placeholders and a guard step that **fails** while the template placeholders (or
     the bundled example target) are still there; `WB_BUILD` builds this repo's own target
     and `WB_RUN` is what the regression step traces. A green run now means the repo's own
     binary was tested.
5. **Platform limit (documented, not changed)**: the userspace ptrace tracer is Linux
   x86_64 only; macOS/arm64 has only the kernel-level route (`kernel/arm64/`, QEMU/HVF).
   On a Mac use a Linux box (egress-a / container) for `wb run/oracle/covloop`; seed
   tooling works everywhere.

## Reproduce the pilot checks (egress-a)

```sh
cd ~/wb-pilot/pcache-proto
W=./tools/world-balance/wb
$W run --seed 7 -- build/pcache-bench selftest             # exit 0 (was exit 1: ttl expiry)
$W run --sched --seed 7 -- build/pcache-bench selftest    # RESULT: MATCH (6476 events)
$W run --sched --seed 7 -- build/pcache-bench visguard    # RESULT: MATCH (4542 events)
$W oracle --bin build/pcache-bench --args selftest \
   --expect-exit 0 --expect-output "selftest OK (errors=0)"   # RESULT: PASS
$W covloop --iters 3 --reps 1 --target build/pcache-bench  # exit 3 (no COV lines), clear message
```

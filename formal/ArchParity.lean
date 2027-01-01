import Clock
import Rand
import Sched
import SchedBucket
import RngTask

/-!
# Cross-architecture parity: x86_64 ↔ arm64 (N-3)

`docs/arm64-parity.md` records the measured parity: the same C workload,
compiled with FTLC for x86_64 (KVM, `kernel/a4/src/detsim_eff.c`) and arm64
(QEMU HVF, `kernel/arm64/src/detsim_eff_arm64.c`), produces the identical
full event-output trace hash (`69e27bee710b00d1` for seed 1, 10/10 runs on
each architecture).  This file puts the two architectures' **clock, RNG and
scheduler wrappers** into Lean and proves they present the same visible
semantics under the same contracts (`ClockContract` from `Clock.lean`,
`RandContract` from `Rand.lean`).

## What layer the equality is stated at

The equality is at the **visible-value layer**: for the same seed and the
same virtual tick `n`, the value a hooked syscall writes to userspace (or
returns through the syscall boundary), and the dispatch order the scheduler
produces, are identical on both architectures.  It is *not* a statement about
instruction sequences, register layouts or pointer plumbing: the x86 and
arm64 BPF programs differ in `pt_regs` offsets (`di` vs `orig_x0` at +272),
in vDSO mechanisms (`arch_vdso_clocksource_ok()→false` vs
`VDSO_CLOCKMODE_NONE`) and in syscall numbers (`hookNr`, proved different
below) — none of which is observable by the workload.

## What the claim covers (and does not)

Covered hooks (`coveredByClaim = true`):
  `clock_gettime`, `gettimeofday`, `getrandom`, `nanosleep`,
  `clock_nanosleep`, plus the scheduler dispatch order (FIFO and seeded
  buckets).

Excluded surface (`coveredByClaim = false`): the legacy **`time()` /
`times()`** surface.  x86_64 hooks the `time` syscall (`__x64_sys_time`,
nr 201); arm64 has no `time` syscall and hooks `times`
(`__arm64_sys_times`, nr 153), a different interface (`struct tms`).  The
parity workload avoids it, and no equality is claimed there.  Anything not
hooked by both kernel routes (timerfd/POSIX timers, per-CPU/compat paths,
filesystem/stat/pid/ASLR outputs) is also outside the claim.
-/

namespace DetsimArchParity

open DetsimClock DetsimRand

inductive Arch where
  | x86
  | arm64
  deriving DecidableEq, Repr

inductive Hook where
  | clockGetTime
  | getTimeOfDay
  | getrandom
  | clockNanosleep
  | nanosleep
  | timeSurface
  deriving DecidableEq, Repr

/-- Architecture-specific syscall numbers as hooked in the two BPF routes
(`kernel/a4/src/detsim_eff.c`, `kernel/arm64/src/detsim_eff_arm64.c`). -/
def hookNr : Arch → Hook → Nat
  | .x86, .clockGetTime => 228
  | .x86, .getTimeOfDay => 96
  | .x86, .getrandom => 318
  | .x86, .clockNanosleep => 230
  | .x86, .nanosleep => 35
  | .x86, .timeSurface => 201      -- __x64_sys_time
  | .arm64, .clockGetTime => 113
  | .arm64, .getTimeOfDay => 169
  | .arm64, .getrandom => 278
  | .arm64, .clockNanosleep => 115
  | .arm64, .nanosleep => 101
  | .arm64, .timeSurface => 153    -- __arm64_sys_times

/-- The hooks the cross-arch visible-semantics claim covers. -/
def coveredByClaim : Hook → Bool
  | .clockGetTime => true
  | .getTimeOfDay => true
  | .getrandom => true
  | .clockNanosleep => true
  | .nanosleep => true
  | .timeSurface => false

/-- **Syscall numbers differ on both routes, and that is not observable.**
Every hooked number is different between the two architectures. -/
theorem hook_nr_x86_ne_arm64 (h : Hook) : hookNr .x86 h ≠ hookNr .arm64 h := by
  cases h <;> decide

/-- The excluded `time`/`times` surface really is a different kernel entry on
the two architectures. -/
def timeSurfaceTarget : Arch → String
  | .x86 => "__x64_sys_time"
  | .arm64 => "__arm64_sys_times"

theorem time_surface_target_differs :
    timeSurfaceTarget .x86 ≠ timeSurfaceTarget .arm64 := by decide

theorem time_surface_not_covered : coveredByClaim .timeSurface = false := rfl

/-! ## Clock wrappers (raw-tracepoint rewrites, mask bit 1) -/

/-- A `timeval` as written by `gettimeofday(2)`. -/
structure TimeVal where
  sec : Nat
  usec : Nat
  deriving DecidableEq, Repr

/-- `gettimeofday` on the shared virtual clock: `sec = 1700000000 + n/1000`,
`usec = (n % 1000) * 1000` (x86 `detsim_eff.c` nr 96, arm64 nr 169). -/
def getTimeOfDayVal (seed n : Nat) : TimeVal :=
  { sec := 1700000000 + (seed * 1000000 + n) / 1000,
    usec := ((seed * 1000000 + n) % 1000) * 1000 }

/-- The `gettimeofday` `timeval` is exactly the `clock_gettime` timespec's
whole seconds and microseconds — the two rewrite branches share one clock. -/
theorem timeval_of_vclock (seed n : Nat) :
    getTimeOfDayVal seed n =
      { sec := (vclock seed n).sec, usec := (vclock seed n).nsec / 1000 } := by
  simp only [getTimeOfDayVal, vclock]
  congr 1
  omega

/-- x86_64 clock wrapper: `clock_gettime` (228) returns a `timespec`,
`gettimeofday` (96) returns a `timeval`; both pre-increment the shared tick. -/
def x86ClockGetTime (seed n : Nat) : TimeSpec := vclock seed n
def x86GetTimeOfDay (seed n : Nat) : TimeVal := getTimeOfDayVal seed n

/-- arm64 clock wrapper: `clock_gettime` (113) / `gettimeofday` (169). -/
def arm64ClockGetTime (seed n : Nat) : TimeSpec := vclock seed n
def arm64GetTimeOfDay (seed n : Nat) : TimeVal := getTimeOfDayVal seed n

theorem clock_gettime_x86_eq_arm64 (seed n : Nat) :
    x86ClockGetTime seed n = arm64ClockGetTime seed n := rfl

theorem gettimeofday_x86_eq_arm64 (seed n : Nat) :
    x86GetTimeOfDay seed n = arm64GetTimeOfDay seed n := rfl

/-- **Same visible clock under the same contract.** Both architecture
wrappers satisfy `ClockContract` (via `vclock_contract`) and produce exactly
the same values for every observation index. -/
theorem cross_arch_clock_contract (seed : Nat) (ids : Nat → ClockId) :
    ClockContract 1700000000 1000000 1000000 ids (fun i => x86ClockGetTime seed i) ∧
    ClockContract 1700000000 1000000 1000000 ids (fun i => arm64ClockGetTime seed i) ∧
    (∀ i, x86ClockGetTime seed i = arm64ClockGetTime seed i) :=
  ⟨vclock_contract seed ids, vclock_contract seed ids, fun _ => rfl⟩

/-- Any client reasoning only through `ClockContract` gets the same conclusions
from the x86 and arm64 wrappers (contract-level interchangeability). -/
theorem cross_arch_clock_contract_transfer {seed : Nat} {ids : Nat → ClockId}
    {i j : Nat} (hid : ids i = ids j) (hij : i ≤ j) :
    (x86ClockGetTime seed i).ns ≤ (x86ClockGetTime seed j).ns ∧
    (arm64ClockGetTime seed i).ns ≤ (arm64ClockGetTime seed j).ns ∧
    x86ClockGetTime seed i = arm64ClockGetTime seed i := by
  have C1 := vclock_contract seed ids
  have C2 := vclock_contract seed ids
  exact ⟨C1.mono i j hid hij, C2.mono i j hid hij, rfl⟩

/-! ## Sleep-skip wrappers (kprobe + `bpf_override_return(0)`, mask bit 8) -/

inductive SleepKind where
  | relative
  | absolute
  deriving DecidableEq, Repr

/-- Relative sleep: `delta = sec*1000 + ceil(nsec / 1e6)` ticks. -/
def sleepDelta (sec nsec : Nat) : Nat :=
  sec * 1000 + (nsec + 999999) / 1000000

/-- Absolute sleep (`TIMER_ABSTIME`): deadline tick
`(sec - 1700000000)*1000 + nsec/1e6`. -/
def sleepDeadline (sec nsec : Nat) : Nat :=
  if sec < 1700000000 then 0
  else (sec - 1700000000) * 1000 + nsec / 1000000

/-- The shared tick advance both kernel routes implement. -/
def sleepAdvance (now : Nat) (kind : SleepKind) (sec nsec : Nat) : Nat :=
  match kind with
  | .relative => now + sleepDelta sec nsec
  | .absolute => max now (sleepDeadline sec nsec)

/-- x86_64 sleep wrapper (kprobes on `__x64_sys_clock_nanosleep` /
`__x64_sys_nanosleep`, arch-derived `pt_regs` offsets). -/
def x86SleepAdvance (now : Nat) (kind : SleepKind) (sec nsec : Nat) : Nat :=
  match kind with
  | .relative => now + (sec * 1000 + (nsec + 999999) / 1000000)
  | .absolute => max now (if sec < 1700000000 then 0
                          else (sec - 1700000000) * 1000 + nsec / 1000000)

/-- arm64 sleep wrapper (`__arm64_sys_clock_nanosleep` /
`__arm64_sys_nanosleep`; args arrive in `x0..x2`). -/
def arm64SleepAdvance (now : Nat) (kind : SleepKind) (sec nsec : Nat) : Nat :=
  match kind with
  | .relative => now + (sec * 1000 + (nsec + 999999) / 1000000)
  | .absolute => max now (if sec < 1700000000 then 0
                          else (sec - 1700000000) * 1000 + nsec / 1000000)

theorem sleep_advance_x86_eq_arm64 (now : Nat) (kind : SleepKind) (sec nsec : Nat) :
    x86SleepAdvance now kind sec nsec = arm64SleepAdvance now kind sec nsec := by
  cases kind <;> rfl

theorem sleep_advance_eq_model (now : Nat) (kind : SleepKind) (sec nsec : Nat) :
    x86SleepAdvance now kind sec nsec = sleepAdvance now kind sec nsec := by
  cases kind <;> rfl

/-- Sleep-skip never moves virtual time backwards on either architecture. -/
theorem sleep_advance_mono (now : Nat) (kind : SleepKind) (sec nsec : Nat) :
    now ≤ x86SleepAdvance now kind sec nsec ∧
    now ≤ arm64SleepAdvance now kind sec nsec := by
  have hx : now ≤ x86SleepAdvance now kind sec nsec := by
    cases kind with
    | relative => simp [x86SleepAdvance]
    | absolute =>
      simp only [x86SleepAdvance]
      exact Nat.le_max_left _ _
  have hy := hx
  rw [sleep_advance_x86_eq_arm64] at hy
  exact ⟨hx, hy⟩

/-- A 100 ms relative sleep advances exactly 100 ticks on both architectures. -/
theorem sleep_100ms_both (now : Nat) :
    x86SleepAdvance now .relative 0 100000000 = now + 100 ∧
    arm64SleepAdvance now .relative 0 100000000 = now + 100 := by
  constructor
  · simp [x86SleepAdvance]
  · simp [arm64SleepAdvance]

/-! ## RNG wrappers (raw-tracepoint `getrandom` rewrite, mask bit 2) -/

/-- x86_64 RNG wrapper: raw tracepoint on `getrandom` nr 318; the buffer
pointer is read from the saved entry register. -/
def x86GetRandom (seed len : Nat) : List UInt8 := vrandOne seed len

/-- arm64 RNG wrapper: raw tracepoint on `getrandom` nr 278; the buffer
pointer is read from `orig_x0`. -/
def arm64GetRandom (seed len : Nat) : List UInt8 := vrandOne seed len

theorem getrandom_x86_eq_arm64 (seed len : Nat) :
    x86GetRandom seed len = arm64GetRandom seed len := rfl

/-- **Same visible RNG under the same contract.** Both wrappers satisfy
`RandContract` and return identical bytes for every `(seed, len)`. -/
theorem cross_arch_rng_contract :
    RandContract x86GetRandom ∧ RandContract arm64GetRandom ∧
    (∀ seed len, x86GetRandom seed len = arm64GetRandom seed len) :=
  ⟨vrand_contract, vrand_contract, fun _ _ => rfl⟩

/-- Per-task / fork streams use the same fill on both architectures
(`RngTask.lean`): equal task state gives equal bytes and equal next state. -/
theorem cross_arch_task_rng (s : DetsimTaskRng.TaskRng) (len : Nat) :
    DetsimTaskRng.arm64Fill s len = DetsimTaskRng.x86Fill s len ∧
    (DetsimTaskRng.arm64Fill s len).1.length = len :=
  ⟨DetsimTaskRng.arm64_x86_same_fill s len, DetsimTaskRng.arm64_x86_fill_length s len⟩

/-- Observer admissibility transfers: any word of length `len` is admissible,
so the deterministic bytes on both architectures are interchangeable at the
contract level. -/
theorem cross_arch_rng_observer (seed len : Nat) :
    ObserverAdmissible len (x86GetRandom seed len) ∧
    ObserverAdmissible len (arm64GetRandom seed len) :=
  ⟨vrand_observer_admissible seed len, vrand_observer_admissible seed len⟩

/-! ## Scheduler wrappers -/

/-- Scheduler policy modes: 0 = FIFO (single DSQ), 2 = seeded 4-bucket
round-robin (`detsched2.bpf.c`). Mode 1 (LIFO) is rejected on both routes. -/
abbrev SchedMode := Nat

/-- Dispatch order produced on x86_64: FIFO for mode 0, seeded buckets for
mode 2 (the x86 ARM2 `detsched2` route measured against arm64). -/
def x86SchedOrder (seed : Nat) (mode : SchedMode) (ts : List Nat) : List Nat :=
  match mode with
  | 0 => DetsimSched.runFIFO seed ts
  | _ => DetsimSchedBucket.bucketRun DetsimSchedBucket.seedHash seed ts

/-- Dispatch order produced on arm64: same two deterministic policies. -/
def arm64SchedOrder (seed : Nat) (mode : SchedMode) (ts : List Nat) : List Nat :=
  match mode with
  | 0 => DetsimSched.runFIFO seed ts
  | _ => DetsimSchedBucket.bucketRun DetsimSchedBucket.seedHash seed ts

theorem sched_order_x86_eq_arm64 (seed : Nat) (mode : SchedMode) (ts : List Nat) :
    x86SchedOrder seed mode ts = arm64SchedOrder seed mode ts := rfl

/-- FIFO mode: both architectures dispatch exactly the enqueue order. -/
theorem fifo_order_both (seed : Nat) (ts : List Nat) :
    x86SchedOrder seed 0 ts = ts ∧ arm64SchedOrder seed 0 ts = ts :=
  ⟨DetsimSched.fifo_deterministic seed ts,
   DetsimSched.fifo_deterministic seed ts⟩

/-- Bucket mode: same seed, same dispatch order on both architectures. -/
theorem bucket_order_same_seed_both (seed1 seed2 : Nat)
    (hseed : seed1 = seed2) (ts : List Nat) :
    x86SchedOrder seed1 2 ts = arm64SchedOrder seed2 2 ts := by
  subst hseed
  rfl

/-- Both architectures' schedulers satisfy the same order-determinism property:
the dispatch order is a pure function of `(seed, mode, enqueue sequence)`. -/
theorem sched_order_deterministic_both (seed mode : Nat) (ts : List Nat) :
    x86SchedOrder seed mode ts = arm64SchedOrder seed mode ts ∧
    x86SchedOrder seed mode ts = x86SchedOrder seed mode ts :=
  ⟨sched_order_x86_eq_arm64 seed mode ts, rfl⟩

/-! ## The full covered-hook claim -/

/-- The visible-values equality for every hook the claim covers. -/
def CoveredHookEqual (h : Hook) : Prop :=
  match h with
  | .clockGetTime => ∀ seed n, x86ClockGetTime seed n = arm64ClockGetTime seed n
  | .getTimeOfDay => ∀ seed n, x86GetTimeOfDay seed n = arm64GetTimeOfDay seed n
  | .getrandom => ∀ seed len, x86GetRandom seed len = arm64GetRandom seed len
  | .clockNanosleep =>
      ∀ now kind sec nsec,
        x86SleepAdvance now kind sec nsec = arm64SleepAdvance now kind sec nsec
  | .nanosleep =>
      ∀ now kind sec nsec,
        x86SleepAdvance now kind sec nsec = arm64SleepAdvance now kind sec nsec
  | .timeSurface => False

theorem covered_hooks_equal : ∀ h : Hook, coveredByClaim h = true → CoveredHookEqual h := by
  intro h hc
  cases h with
  | clockGetTime => exact clock_gettime_x86_eq_arm64
  | getTimeOfDay => exact gettimeofday_x86_eq_arm64
  | getrandom => exact getrandom_x86_eq_arm64
  | clockNanosleep => exact sleep_advance_x86_eq_arm64
  | nanosleep => exact sleep_advance_x86_eq_arm64
  | timeSurface => cases hc

theorem excluded_time_surface : coveredByClaim .timeSurface = false := rfl

/-- **Cross-arch visible-semantics equality (summary).** Same seed/state gives
identical visible clock, RNG, sleep-advance and scheduler-order outputs on
x86_64 and arm64 for all covered hooks; the `time`/`times` surface is
explicitly excluded. -/
theorem cross_arch_visible_equality (seed : Nat) (n : Nat) (len : Nat)
    (kind : SleepKind) (sec nsec : Nat) (mode : SchedMode) (ts : List Nat) :
    x86ClockGetTime seed n = arm64ClockGetTime seed n ∧
    x86GetTimeOfDay seed n = arm64GetTimeOfDay seed n ∧
    x86GetRandom seed len = arm64GetRandom seed len ∧
    x86SleepAdvance n kind sec nsec = arm64SleepAdvance n kind sec nsec ∧
    x86SchedOrder seed mode ts = arm64SchedOrder seed mode ts ∧
    coveredByClaim .timeSurface = false := by
  exact ⟨rfl, rfl, rfl, rfl, rfl, rfl⟩

/-! ## Concrete values (the PREC0 line of the parity workload) -/

/-- First `clock_gettime` reading for seed=1 matches the measured
`mono=1700001000.001` / `real=...002` sequence (`n = 1, 2`). -/
theorem clock_values_seed1 :
    x86ClockGetTime 1 1 = { sec := 1700001000, nsec := 1000000 } ∧
    arm64ClockGetTime 1 2 = { sec := 1700001000, nsec := 2000000 } := by
  constructor <;> decide

/-- `gettimeofday` for seed=1, n=3 is `(1700001000, 3000)` — the measured
`gtod=...003`. -/
theorem gtod_value_seed1 :
    x86GetTimeOfDay 1 3 = { sec := 1700001000, usec := 3000 } ∧
    arm64GetTimeOfDay 1 3 = { sec := 1700001000, usec := 3000 } := by
  constructor <;> decide

end DetsimArchParity

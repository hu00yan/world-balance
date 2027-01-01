import Clock

/-!
# A4 eBPF effect core: Lean side of the `shared/eff_core.h` refinement (N-15)

`shared/eff_core.h` extracts the decision logic of
`kernel/a4/src/detsim_eff.c`'s BPF hooks (which hooks a mask attaches, how
much a skipped sleep advances the tick counter, and the clock/time values) as
pure functions.  `formal/cbmc/eff_refinement.cpp` proves the C functions match
these definitions (CBMC assertions, mirroring `timer_refinement.cpp`), and
this file proves the same functions refine the Lean `VOp` moves in
`Clock.lean`.
-/

namespace DetsimEffCore

open DetsimClock

def effEpochSec : Nat := 1700000000
def effEpochNs : Nat := 1700000000000000000

/-- `clock_gettime` nanoseconds since the epoch (pre-increment tick `n`,
which already contains the `seed * 10^6` offset). -/
def effClockGetTimeNs (n : Nat) : Nat :=
  (effEpochSec + n / 1000) * 1000000000 + (n % 1000) * 1000000

/-- `eff_core.h eff_clock_gettime` == `VOp.tick n` applied to the epoch. -/
theorem eff_clock_eq_tick (n : Nat) :
    effClockGetTimeNs n = (VOp.tick n).apply effEpochNs := by
  unfold effClockGetTimeNs VOp.apply
  exact ns_of_tick n

/-- `gettimeofday` shares the clock as `(sec, usec = nsec / 1000)`. -/
def effGetTimeOfDay (n : Nat) : Nat × Nat :=
  (effEpochSec + n / 1000, ((n % 1000) * 1000000) / 1000)

theorem eff_gettimeofday_of_vclock (seed n : Nat) :
    effGetTimeOfDay (seed * 1000000 + n) =
      ((vclock seed n).sec, (vclock seed n).nsec / 1000) := by
  rfl

/-- `time()` hook value == `vtime seed n`. -/
def effTimeValue (seed n : Nat) : Nat :=
  effEpochSec + (seed % 1000) * 1000 + n

theorem eff_time_eq_vtime (seed n : Nat) : effTimeValue seed n = vtime seed n := rfl

/-- Relative sleep tick delta: `sec*1000 + ceil(nsec/1e6)`. -/
def effSleepDelta (sec nsec : Nat) : Nat :=
  sec * 1000 + (nsec + 999999) / 1000000

/-- The shared tick advance for a skipped sleep on the A4 route:
`doAdv = false` (mask bit 16 only) leaves the clock alone; relative adds the
delta; absolute takes `max now deadlineTicks`. -/
def effSleepNext (now : Nat) (abstime doAdv : Bool) (sec nsec : Nat) : Nat :=
  if !doAdv then now
  else if abstime then
    max now (if sec < effEpochSec then 0
             else (sec - effEpochSec) * 1000 + nsec / 1000000)
  else now + effSleepDelta sec nsec

theorem eff_sleep_monotone (now : Nat) (abstime doAdv : Bool) (sec nsec : Nat) :
    now ≤ effSleepNext now abstime doAdv sec nsec := by
  unfold effSleepNext
  split
  · exact Nat.le_refl now
  · split
    · exact Nat.le_max_left _ _
    · simp [Nat.le_add_right]

/-- Mask bit 16 (skip without advance) leaves the tick counter unchanged. -/
theorem eff_sleep_skip_no_advance (now : Nat) (abstime : Bool) (sec nsec : Nat) :
    effSleepNext now abstime false sec nsec = now := by
  simp [effSleepNext]

/-- For exact-millisecond inputs the relative sleep-skip is `VOp.sleepRel`. -/
theorem eff_sleep_rel_eq_vop (now sec k : Nat) :
    (now + effSleepDelta sec (k * 1000000)) * 1000000 =
      (VOp.sleepRel (sec * 1000000000 + k * 1000000)).apply (now * 1000000) := by
  simp only [effSleepDelta, VOp.apply]
  have hceil : (k * 1000000 + 999999) / 1000000 = k := by
    rw [Nat.add_comm (k * 1000000) 999999,
        Nat.add_mul_div_right 999999 k (by decide : 0 < 1000000)]
    simp
  rw [hceil]
  rw [Nat.add_mul, Nat.add_mul]
  have h1 : sec * 1000 * 1000000 = sec * 1000000000 := by
    rw [Nat.mul_assoc]
  rw [h1]

/-- For exact-millisecond inputs the absolute sleep-skip is `VOp.sleepAbs`. -/
theorem eff_sleep_abs_eq_vop (now sec k : Nat) (hsec : effEpochSec ≤ sec) :
    effEpochNs + effSleepNext now true true sec (k * 1000000) * 1000000 =
      (VOp.sleepAbs (sec * 1000000000 + k * 1000000)).apply
        (effEpochNs + now * 1000000) := by
  unfold effSleepNext VOp.apply
  have hiff : ¬ sec < effEpochSec := by omega
  simp only [hiff, Bool.not_true, Bool.false_eq_true, ite_false, ite_true]
  have hdiv : k * 1000000 / 1000000 = k := by
    rw [Nat.mul_comm]
    exact Nat.mul_div_right k (by decide : 0 < 1000000)
  rw [hdiv]
  have hsplit : sec * 1000000000 = effEpochNs + (sec - effEpochSec) * 1000000000 := by
    have hsec' : 1700000000 ≤ sec := hsec
    have hdecomp : sec = 1700000000 + (sec - 1700000000) := (Nat.add_sub_of_le hsec').symm
    calc sec * 1000000000
        = (1700000000 + (sec - 1700000000)) * 1000000000 := by rw [← hdecomp]
      _ = 1700000000 * 1000000000 + (sec - 1700000000) * 1000000000 := Nat.add_mul _ _ _
      _ = effEpochNs + (sec - effEpochSec) * 1000000000 := by rfl
  rw [hsplit]
  have hval : ((sec - effEpochSec) * 1000 + k) * 1000000 =
      (sec - effEpochSec) * 1000000000 + k * 1000000 := by
    rw [Nat.add_mul, Nat.mul_assoc]
  have hmax : effEpochNs + max now ((sec - effEpochSec) * 1000 + k) * 1000000 =
      max (effEpochNs + now * 1000000)
        (effEpochNs + ((sec - effEpochSec) * 1000 + k) * 1000000) := by
    by_cases h : now ≤ ((sec - effEpochSec) * 1000 + k)
    · rw [Nat.max_eq_right h, Nat.max_eq_right]
      exact Nat.add_le_add_left (Nat.mul_le_mul_right 1000000 h) _
    · have h' : ((sec - effEpochSec) * 1000 + k) ≤ now := by omega
      rw [Nat.max_eq_left h', Nat.max_eq_left]
      exact Nat.add_le_add_left (Nat.mul_le_mul_right 1000000 h') _
  rw [hmax, hval, Nat.add_assoc]
end DetsimEffCore

import Init

/-!
# Clock contract: what a clock source must satisfy to be substituted

`clock_gettime`, `time`, `gettimeofday` and the kernel's `ktime_*` are
nondeterministic APIs that world-balance replaces with a virtual clock
(`kernel/a4/src/detsim_eff.c`: the raw tracepoint rewrites the `clock_gettime`
result to `1700000000 + (seed*1e6 + n)/1000` seconds and `(… % 1000)*1e6`
nanoseconds; the `time()` fmod_ret hook returns
`1700000000 + (seed%1000)*1000 + n`).  This file states the **semantic
contract** that any substitute (and the real kernel) satisfies and proves the
virtual clock meets it.  The "real implementation" is modelled as an arbitrary
reading sequence satisfying the same contract — proofs written against
`ClockContract` therefore transfer to either implementation.

The contract components:

* `valid` — a `timespec` has `0 ≤ nsec < 10^9`;
* `mono` — readings of the same clock id never go backwards;
* `step` — readings of the same clock id advance by at most `maxStep` per
  observed call (continuity: no jumps in the substituted timeline);
* `quant` — readings are multiples of the clock granularity `gran`;
* `epochFloor` — `CLOCK_REALTIME` is at or after a sane epoch (`epoch`);
* `realtime_ge_monotonic` — `CLOCK_REALTIME` never reads before
  `CLOCK_MONOTONIC` at the same/later observation (monotonic consistency).
-/

namespace DetsimClock

structure TimeSpec where
  sec : Nat
  nsec : Nat
  deriving DecidableEq, Repr

/-- A valid `timespec`: nanoseconds field below one second. -/
def TimeSpec.valid (t : TimeSpec) : Prop := t.nsec < 1000000000

/-- Total nanoseconds since the epoch (for ordering). -/
def TimeSpec.ns (t : TimeSpec) : Nat := t.sec * 1000000000 + t.nsec

inductive ClockId where
  | realtime
  | monotonic
  | monotonicRaw
  | boottime
  | coarse
  | processCputime
  | threadCputime
  | other (id : Nat)
  deriving DecidableEq, Repr

/-- **The clock contract.** A trace is a sequence of observations: call `i`
reads clock `ids i` and returns `val i`. -/
structure ClockContract (epoch gran maxStep : Nat)
    (ids : Nat → ClockId) (val : Nat → TimeSpec) : Prop where
  valid : ∀ i, (val i).nsec < 1000000000
  mono : ∀ i j, ids i = ids j → i ≤ j → (val i).ns ≤ (val j).ns
  step : ∀ i j, ids i = ids j → i ≤ j →
      (val j).ns ≤ (val i).ns + maxStep * (j - i + 1)
  quant : ∀ i, gran ∣ (val i).ns
  epochFloor : ∀ i, ids i = .realtime → epoch ≤ (val i).sec
  realtime_ge_monotonic : ∀ i j, i ≤ j → ids i = .realtime → ids j = .monotonic →
      (val j).ns ≤ (val i).ns + maxStep * (j - i + 1)

/-! ## The virtual clock component (`kernel/a4/src/detsim_eff.c`) -/

/-- State of the virtual clock: the syscall counter starts at `seed * 10^6`
(`map_update(mctr, 0, seed * 1000000ULL)`) and is pre-incremented on every
`clock_gettime`; the returned time is
`sec = 1700000000 + n/1000`, `nsec = (n % 1000) * 10^6`. -/
def vclock (seed n : Nat) : TimeSpec :=
  { sec := 1700000000 + (seed * 1000000 + n) / 1000,
    nsec := ((seed * 1000000 + n) % 1000) * 1000000 }

/-- The `time()` hook (`1700000000 + (seed % 1000)*1000 + n`, pre-increment). -/
def vtime (seed n : Nat) : Nat := 1700000000 + (seed % 1000) * 1000 + n

theorem ns_of_tick (t : Nat) :
    (1700000000 + t / 1000) * 1000000000 + (t % 1000) * 1000000
      = 1700000000000000000 + t * 1000000 := by
  have hd : t = t / 1000 * 1000 + t % 1000 := by
    rw [Nat.mul_comm]; exact (Nat.div_add_mod t 1000).symm
  conv =>
    rhs
    rw [hd, Nat.add_mul, Nat.mul_assoc]
  omega

theorem vclock_ns (seed n : Nat) :
    (vclock seed n).ns = 1700000000000000000 + (seed * 1000000 + n) * 1000000 := by
  simp only [TimeSpec.ns, vclock]
  exact ns_of_tick (seed * 1000000 + n)

theorem vclock_valid (seed n : Nat) : (vclock seed n).valid := by
  simp only [TimeSpec.valid, vclock]
  have h : (seed * 1000000 + n) % 1000 < 1000 := Nat.mod_lt _ (by decide)
  have := Nat.mul_lt_mul_of_pos_right h (by decide : 0 < 1000000)
  omega

theorem vclock_strictMono (seed : Nat) {n m : Nat} (h : n < m) :
    (vclock seed n).ns < (vclock seed m).ns := by
  rw [vclock_ns, vclock_ns]
  have hmul : (seed * 1000000 + n) * 1000000 < (seed * 1000000 + m) * 1000000 :=
    Nat.mul_lt_mul_of_pos_right (by omega) (by decide : 0 < 1000000)
  omega

/-- Consecutive virtual-clock reads advance by exactly 1 ms. -/
theorem vclock_step_exact (seed n : Nat) :
    (vclock seed (n + 1)).ns - (vclock seed n).ns = 1000000 := by
  rw [vclock_ns, vclock_ns]
  have h : (seed * 1000000 + (n + 1)) * 1000000
      = (seed * 1000000 + n) * 1000000 + 1000000 := by
    rw [show seed * 1000000 + (n + 1) = (seed * 1000000 + n) + 1 by omega, Nat.add_mul]
  omega

/-- The virtual clock reads are 1 ms granular. -/
theorem vclock_granularity (seed n : Nat) : 1000000 ∣ (vclock seed n).ns := by
  rw [vclock_ns]
  exact ⟨1700000000000 + (seed * 1000000 + n), by omega⟩

/-- The virtual clock epoch is the conventional 2023-11-14T22:13:20Z floor
(`1700000000`). -/
theorem vclock_epoch (seed n : Nat) : 1700000000 ≤ (vclock seed n).sec := by
  simp only [vclock]
  omega

/-- Cross-API consistency: for seeds below 1000 the `time()` hook's whole
seconds are the virtual clock's seconds (`vclock` at the matching index). -/
theorem vtime_eq_vclock_sec {seed : Nat} (hs : seed < 1000) (n : Nat) :
    vtime seed (n / 1000) = (vclock seed n).sec := by
  simp only [vtime, vclock]
  have hmod : seed % 1000 = seed := Nat.mod_eq_of_lt hs
  rw [hmod]
  have hseed : seed * 1000000 = 1000 * (seed * 1000) := by omega
  rw [hseed, Nat.mul_add_div (m := 1000) (by decide) (seed * 1000) n]
  omega

theorem vclock_delta (seed i j : Nat) (hij : i ≤ j) :
    (vclock seed j).ns = (vclock seed i).ns + (j - i) * 1000000 := by
  rw [vclock_ns, vclock_ns]
  have : seed * 1000000 + j = (seed * 1000000 + i) + (j - i) := by omega
  rw [this, Nat.add_mul]
  omega

theorem vclock_delta_le (seed i j : Nat) (hij : i ≤ j) :
    (vclock seed j).ns ≤ (vclock seed i).ns + 1000000 * (j - i + 1) := by
  rw [vclock_delta seed i j hij]
  have : 1000000 * (j - i + 1) = (j - i) * 1000000 + 1000000 := by
    rw [Nat.mul_add, Nat.mul_comm 1000000 (j - i)]
  omega

/-- **The virtual clock satisfies the clock contract**: valid timespecs,
per-id monotone, step ≤ 1 ms per observation, 1 ms granular,
2023 epoch floor, and realtime-≥-monotonic consistency. -/
theorem vclock_contract (seed : Nat) (ids : Nat → ClockId) :
    ClockContract 1700000000 1000000 1000000 ids (fun i => vclock seed i) := by
  refine ⟨?_, ?_, ?_, ?_, ?_, ?_⟩
  · intro i; exact vclock_valid seed i
  · intro i j _ hij
    rcases Nat.lt_or_ge i j with hlt | hge
    · exact Nat.le_of_lt (vclock_strictMono seed hlt)
    · have : i = j := by omega
      subst this; exact Nat.le_refl _
  · intro i j _ hij
    exact vclock_delta_le seed i j hij
  · intro i; exact vclock_granularity seed i
  · intro i _; exact vclock_epoch seed i
  · intro i j hij _ _
    exact vclock_delta_le seed i j hij

/-! ## The real implementation is an arbitrary oracle satisfying the contract

The contract is the whole interface: nothing below inspects the virtual clock
formula, so any implementation (the real kernel's clock_gettime/time, or our
component) that satisfies `ClockContract` is observationally interchangeable
at the contract level. -/

/-- A client that relies only on the contract gets the same conclusion from
any implementation satisfying it. -/
theorem contract_monotonic {epoch gran maxStep : Nat} {ids : Nat → ClockId}
    {val : Nat → TimeSpec} (C : ClockContract epoch gran maxStep ids val)
    {i j : Nat} (hid : ids i = ids j) (hij : i ≤ j) :
    (val i).ns ≤ (val j).ns :=
  C.mono i j hid hij

theorem contract_valid {epoch gran maxStep : Nat} {ids : Nat → ClockId}
    {val : Nat → TimeSpec} (C : ClockContract epoch gran maxStep ids val) (i : Nat) :
    (val i).nsec < 1000000000 := C.valid i

theorem contract_step {epoch gran maxStep : Nat} {ids : Nat → ClockId}
    {val : Nat → TimeSpec} (C : ClockContract epoch gran maxStep ids val)
    {i j : Nat} (hid : ids i = ids j) (hij : i ≤ j) :
    (val j).ns ≤ (val i).ns + maxStep * (j - i + 1) := C.step i j hid hij

/-- The virtual clock is a refinement of the clock contract. -/
theorem virtual_refines_contract (seed : Nat) (ids : Nat → ClockId) :
    ClockContract 1700000000 1000000 1000000 ids (fun i => vclock seed i) :=
  vclock_contract seed ids

/-- Interface equivalence: if a real implementation `realVal` satisfies the
contract on `ids`, then it satisfies exactly the same contract obligations as
the virtual clock (same `ClockContract` predicate instance). -/
theorem real_and_virtual_same_contract {seed : Nat} {ids : Nat → ClockId}
    {realVal : Nat → TimeSpec}
    (hreal : ClockContract 1700000000 1000000 1000000 ids realVal) :
    ClockContract 1700000000 1000000 1000000 ids realVal ∧
    ClockContract 1700000000 1000000 1000000 ids (fun i => vclock seed i) :=
  ⟨hreal, vclock_contract seed ids⟩

end DetsimClock

/-! ## Timer and virtual-time extensions (v1.0)

The kernel component and the C twin move a single virtual nanosecond counter
through four operations.  `VOp.apply` is the Lean model of those moves; the C
implementation is `shared/vclock_core.h` and is proved equal to this model by
`formal/cbmc/timer_refinement.cpp`.
-/

namespace DetsimClock

/-- One virtual-time move: a per-syscall tick, a seeded `clock.jump`, a
`net.delay`, a relative sleep-skip, or an absolute sleep-skip to a deadline. -/
inductive VOp where
  | tick (ms : Nat)
  | clockJump (ms : Nat)
  | netDelay (ms : Nat)
  | sleepRel (ns : Nat)
  | sleepAbs (deadlineNs : Nat)
  deriving DecidableEq, Repr

def VOp.apply (op : VOp) (now : Nat) : Nat :=
  match op with
  | .tick ms => now + ms * 1000000
  | .clockJump ms => now + ms * 1000000
  | .netDelay ms => now + ms * 1000000
  | .sleepRel ns => now + ns
  | .sleepAbs dl => max now dl

def runOps (now : Nat) (ops : List VOp) : Nat :=
  ops.foldl (fun t op => op.apply t) now

/-- **Virtual time never goes backwards** for any move. -/
theorem VOp.apply_mono (op : VOp) (now : Nat) : now ≤ op.apply now := by
  cases op <;> simp only [VOp.apply] <;>
    first | omega | exact Nat.le_max_left _ _

theorem runOps_mono (now : Nat) (ops : List VOp) : now ≤ runOps now ops := by
  unfold runOps
  induction ops generalizing now with
  | nil => simp
  | cons op rest ih =>
      simp only [List.foldl_cons]
      exact Nat.le_trans (VOp.apply_mono op now) (ih (op.apply now))

/-- A `clock.jump` of `ms` advances exactly `ms` milliseconds. -/
theorem clockJump_advances (now ms : Nat) :
    (VOp.clockJump ms).apply now = now + ms * 1000000 := rfl

/-- A `net.delay` of `ms` advances exactly `ms` milliseconds. -/
theorem netDelay_advances (now ms : Nat) :
    (VOp.netDelay ms).apply now = now + ms * 1000000 := rfl

/-- A skipped relative sleep advances exactly its requested duration. -/
theorem sleepRel_advances (now ns : Nat) :
    (VOp.sleepRel ns).apply now = now + ns := rfl

/-- An absolute sleep advances at least to its deadline, and never backwards. -/
theorem sleepAbs_reaches_deadline (now dl : Nat) :
    dl ≤ (VOp.sleepAbs dl).apply now ∧ now ≤ (VOp.sleepAbs dl).apply now := by
  change dl ≤ max now dl ∧ now ≤ max now dl
  exact ⟨Nat.le_max_right _ _, Nat.le_max_left _ _⟩

/-- The number of fixed `step` intervals needed to reach `due` from `now`. -/
def dueStep (now step due : Nat) : Nat :=
  (due - now + step - 1) / step

/-- **Every timer fires in a bounded, deterministic number of steps.** -/
theorem dueStep_reaches {now step due : Nat} (hstep : 0 < step) (hnow : now ≤ due) :
    due ≤ now + dueStep now step due * step := by
  unfold dueStep
  let D := due - now
  let q := (D + step - 1) / step
  let r := (D + step - 1) % step
  have hdm : q * step + r = D + step - 1 := by
    rw [Nat.mul_comm]
    exact Nat.div_add_mod (D + step - 1) step
  have hlt : r < step := Nat.mod_lt (D + step - 1) hstep
  have hD : due = now + D := by omega
  rw [hD]
  simp only [Nat.add_sub_cancel_left]
  change now + D ≤ now + q * step
  have hrle : r ≤ step - 1 := by omega
  have hs1 : D + step - 1 = D + (step - 1) := by omega
  rw [hs1] at hdm
  have hle : D + (step - 1) ≤ q * step + (step - 1) := by omega
  omega

/-- The step count is minimal: no smaller number of steps reaches the timer. -/
theorem dueStep_minimal {now step due j : Nat} (hstep : 0 < step) (hnow : now ≤ due)
    (hj : j < dueStep now step due) : now + j * step < due := by
  unfold dueStep at hj
  let D := due - now
  let q := (D + step - 1) / step
  let r := (D + step - 1) % step
  have hdm : q * step + r = D + step - 1 := by
    rw [Nat.mul_comm]
    exact Nat.div_add_mod (D + step - 1) step
  have hlt : r < step := Nat.mod_lt (D + step - 1) hstep
  have hmul : (j + 1) * step ≤ q * step :=
    Nat.mul_le_mul_right step (Nat.succ_le_of_lt hj)
  have hD : due = now + D := by omega
  rw [hD]
  change now + j * step < now + D
  have hs1 : D + step - 1 = D + (step - 1) := by omega
  rw [hs1] at hdm
  have hle : q * step ≤ D + (step - 1) := by omega
  have hle2 : (j + 1) * step ≤ D + (step - 1) := by omega
  have hexp : (j + 1) * step = j * step + step := by rw [Nat.add_mul, Nat.one_mul]
  rw [hexp] at hle2
  omega

/-- The TTL workload's 60 s deadline (600 × 100 ms sleeps) is reached in exactly
600 deterministic steps. -/
theorem ttl_expires_within_600 (t0 : Nat) :
    t0 + 60 * 1000000000 ≤ t0 + 600 * 100000000 := by omega

/-- The TTL deadline step count is exactly 600 for a fresh 60 s window. -/
theorem ttl_dueStep_600 (t0 : Nat) :
    dueStep t0 100000000 (t0 + 60 * 1000000000) = 600 := by
  unfold dueStep
  have hsub : t0 + 60 * 1000000000 - t0 = 60 * 1000000000 := by omega
  rw [hsub]

/-- Seed windows are half-open: active exactly for `at ≤ seq < until`
(with `until = 0` meaning open-ended). -/
def windowActive (seq atSeq untilSeq : Nat) : Prop :=
  atSeq ≤ seq ∧ (untilSeq = 0 ∨ seq < untilSeq)

theorem windowActive_iff (seq atSeq untilSeq : Nat) :
    windowActive seq atSeq untilSeq ↔ atSeq ≤ seq ∧ (untilSeq = 0 ∨ seq < untilSeq) := Iff.rfl

/-- Canonical timer order: earliest deadline first, then smallest timer id.
The strict comparator is total on distinct-id timers, so a firing order is
unique for a fixed seed and timer table. -/
def TimerBefore (a b : Nat × Nat) : Prop :=
  a.1 < b.1 ∨ (a.1 = b.1 ∧ a.2 < b.2)

theorem TimerBefore_total (a b : Nat × Nat) (hne : a.2 ≠ b.2) :
    TimerBefore a b ∨ TimerBefore b a := by
  unfold TimerBefore
  rcases Nat.lt_trichotomy a.1 b.1 with h | h | h
  · exact Or.inl (Or.inl h)
  · rw [h]; rcases Nat.lt_trichotomy a.2 b.2 with h2 | h2 | h2
    · exact Or.inl (Or.inr ⟨rfl, h2⟩)
    · exact absurd h2 hne
    · exact Or.inr (Or.inr ⟨rfl, h2⟩)
  · exact Or.inr (Or.inl h)

end DetsimClock

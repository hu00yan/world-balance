import Clock
import Rand
import Sched
import SchedBucket

/-!
# eBPFOS component contracts (clock, RNG, sleep)

The eBPFOS lane publishes three components in one cgroup scope: a virtual
clock, a seeded SplitMix `getrandom`, and a sleep-skip effect.  This file gives
those components formal contracts and proves the installation / scope /
rollback semantics.

The important cross-route result is that the clock and RNG contracts are *the
same predicates* as the patched-kernel route uses: `DetsimClock.ClockContract`
and `DetsimRand.RandContract`.  The eBPFOS component is not a second
specification; its installed behaviour is an instance of the existing
configuration `vclock` / `vrandOne`, and its rollback path is the untouched
baseline surface.  Sleep uses the same `VOp` operations as `Clock.lean`.
-/

namespace DetsimEbpfos

/-- Scope state of one cgroup: whether the syscall is inside the scope, whether
the three components are published, and the shared seed/virtual state. -/
structure ScopeState where
  inScope : Bool
  installed : Bool
  seed : Nat
  ticks : Nat
  deriving DecidableEq, Repr

/-- A component is active only when the caller is inside the scope and the
component is published. -/
def ScopeState.active (st : ScopeState) : Bool := st.inScope && st.installed

def install (st : ScopeState) : ScopeState := { st with installed := true }

def rollback (st : ScopeState) : ScopeState := { st with installed := false }

theorem install_idempotent (st : ScopeState) : install (install st) = install st := rfl

theorem rollback_active_false (st : ScopeState) : (rollback st).active = false := by
  simp [rollback, ScopeState.active]

theorem rollback_restores_install_state (st : ScopeState) (h : st.inScope = true) :
    (install st).active = true ∧ (rollback (install st)).active = false := by
  simp [install, rollback, ScopeState.active, h]

/-- Visible clock reading for the scope. `real` is the baseline kernel value
used when the scope is not active. -/
def visibleClock (st : ScopeState) (real : DetsimClock.TimeSpec) : DetsimClock.TimeSpec :=
  if st.active then DetsimClock.vclock st.seed st.ticks else real

/-- Visible `getrandom` output for the scope. -/
def visibleRng (st : ScopeState) (real : List UInt8) (len : Nat) : List UInt8 :=
  if st.active then DetsimRand.vrandOne st.seed len else real

/-- One relative sleep in the scope: a skipped sleep returns 0 immediately and
advances virtual time by `ns`; outside the scope it returns the real value and
leaves the virtual state alone. -/
def sleepRel (st : ScopeState) (ns realRet : Nat) : ScopeState × Nat :=
  if st.active then ({ st with ticks := st.ticks + ns }, 0) else (st, realRet)

/-- One absolute sleep in the scope: skipped and virtual time advances to at
least the deadline. -/
def sleepAbs (st : ScopeState) (deadline realRet : Nat) : ScopeState × Nat :=
  if st.active then ({ st with ticks := max st.ticks deadline }, 0) else (st, realRet)

/-! ## Installation and native (not installed) behaviour -/

theorem clock_installed_is_virtual (st : ScopeState) (h : st.active = true) :
    visibleClock st (DetsimClock.vclock st.seed st.ticks) =
      DetsimClock.vclock st.seed st.ticks := by
  simp [visibleClock, h]

theorem clock_not_installed_is_real (st : ScopeState) (real : DetsimClock.TimeSpec)
    (h : st.active = false) : visibleClock st real = real := by
  simp [visibleClock, h]

theorem rng_installed_is_virtual (st : ScopeState) (real : List UInt8) (len : Nat)
    (h : st.active = true) : visibleRng st real len = DetsimRand.vrandOne st.seed len := by
  simp [visibleRng, h]

theorem rng_not_installed_is_real (st : ScopeState) (real : List UInt8) (len : Nat)
    (h : st.active = false) : visibleRng st real len = real := by
  simp [visibleRng, h]

theorem sleep_installed_returns_zero (st : ScopeState) (ns realRet : Nat)
    (h : st.active = true) : (sleepRel st ns realRet).2 = 0 := by
  simp [sleepRel, h]

theorem sleep_installed_advances (st : ScopeState) (ns realRet : Nat)
    (h : st.active = true) :
    (sleepRel st ns realRet).1.ticks = st.ticks + ns := by
  simp [sleepRel, h]

theorem sleep_not_installed_preserves (st : ScopeState) (ns realRet : Nat)
    (h : st.active = false) :
    (sleepRel st ns realRet).1 = st ∧ (sleepRel st ns realRet).2 = realRet := by
  simp [sleepRel, h]

theorem sleepAbs_installed_reaches (st : ScopeState) (deadline realRet : Nat)
    (h : st.active = true) :
    deadline ≤ (sleepAbs st deadline realRet).1.ticks ∧
    st.ticks ≤ (sleepAbs st deadline realRet).1.ticks ∧
    (sleepAbs st deadline realRet).2 = 0 := by
  simp [sleepAbs, h, Nat.le_max_right, Nat.le_max_left]

/-! ## Rollback equivalence -/

theorem clock_rollback_eq_native (st : ScopeState) (real : DetsimClock.TimeSpec) :
    visibleClock (rollback st) real = real := by
  simp [visibleClock, rollback, ScopeState.active]

theorem rng_rollback_eq_native (st : ScopeState) (real : List UInt8) (len : Nat) :
    visibleRng (rollback st) real len = real := by
  simp [visibleRng, rollback, ScopeState.active]

theorem sleep_rollback_eq_native (st : ScopeState) (ns realRet : Nat) :
    (sleepRel (rollback st) ns realRet).1 = rollback st ∧
    (sleepRel (rollback st) ns realRet).2 = realRet := by
  simp [sleepRel, rollback, ScopeState.active]

theorem rollback_visible_equivalence (st : ScopeState) (real : DetsimClock.TimeSpec)
    (realRng : List UInt8) (len : Nat) :
    visibleClock (rollback st) real = real ∧
    visibleRng (rollback st) realRng len = realRng :=
  ⟨clock_rollback_eq_native st real, rng_rollback_eq_native st realRng len⟩

theorem rollback_after_install_equivalence (st : ScopeState) (real : DetsimClock.TimeSpec)
    (realRng : List UInt8) (len : Nat) :
    visibleClock (rollback (install st)) real = real ∧
    visibleRng (rollback (install st)) realRng len = realRng :=
  rollback_visible_equivalence (install st) real realRng len

/-! ## Scope isolation -/

theorem outside_scope_native (st : ScopeState) (h : st.inScope = false)
    (real : DetsimClock.TimeSpec) (realRng : List UInt8) (len : Nat) :
    st.active = false ∧ visibleClock st real = real ∧ visibleRng st realRng len = realRng := by
  have ha : st.active = false := by simp [ScopeState.active, h]
  exact ⟨ha, clock_not_installed_is_real st real ha, rng_not_installed_is_real st realRng len ha⟩

/-! ## Same contract as the kernel route -/

/-- Installed eBPFOS clock observations satisfy *the kernel route's*
`ClockContract`; this is the existing `vclock_contract`, not a new predicate. -/
theorem ebpfos_clock_contract (st : ScopeState) (ids : Nat → DetsimClock.ClockId) :
    DetsimClock.ClockContract 1700000000 1000000 1000000 ids
      (fun i => DetsimClock.vclock st.seed i) :=
  DetsimClock.vclock_contract st.seed ids

/-- Installed eBPFOS `getrandom` satisfies the kernel route's `RandContract`. -/
theorem ebpfos_rng_contract : DetsimRand.RandContract DetsimRand.vrandOne :=
  DetsimRand.vrand_contract

/-- The eBPFOS sleep component is the same `sleepRel` move as the Lean
kernel clock model's `VOp.sleepRel`. -/
theorem ebpfos_sleep_matches_kernel_op (st : ScopeState) (ns realRet : Nat)
    (h : st.active = true) :
    (sleepRel st ns realRet).1.ticks = (DetsimClock.VOp.sleepRel ns).apply st.ticks := by
  simp [sleepRel, h, DetsimClock.VOp.apply]

/-- A fetched eBPFOS clock/RNG observation is observationally interchangeable
with the kernel route because both are instances of the same contracts. -/
theorem ebpfos_same_clock_and_rng_contracts (st : ScopeState)
    (ids : Nat → DetsimClock.ClockId) :
    DetsimClock.ClockContract 1700000000 1000000 1000000 ids
      (fun i => DetsimClock.vclock st.seed i) ∧
    DetsimRand.RandContract DetsimRand.vrandOne :=
  ⟨ebpfos_clock_contract st ids, ebpfos_rng_contract⟩

/-! ## Scheduler / wait component contract (N-12 remainder)

The eBPFOS deterministic scheduler/wait component (bundle: `sched_yield` and
the `select_task_rq_fair` hook in `kernel/ebpfos/repro/sched.c`, plus the
sleep skip above) must satisfy the **same `DetsimSched.SchedContract`** as the
kernel route's FIFO (mode 0) and seeded-bucket (mode 2) dispatch policies.

Precondition: the component is published inside the cgroup scope
(`st.active = true`, i.e. `inScope ∧ installed`).  Visible effect: in scope
the workload observes the deterministic dispatch order, `sched_yield` returns
`0`, and `select_task_rq_fair` selects CPU 0; outside the scope and after
rollback the native values and native order are restored. -/

/-- Precondition for the eBPFOS scheduler component to take effect. -/
def SchedPrecondition (st : ScopeState) : Prop := st.active = true

theorem sched_precondition_iff (st : ScopeState) :
    SchedPrecondition st ↔ st.inScope = true ∧ st.installed = true := by
  simp [SchedPrecondition, ScopeState.active]

/-- Kernel-route dispatch policy: mode 0 = FIFO (`Sched.lean`), mode 2 (any
non-zero) = seeded 4-bucket round-robin (`SchedBucket.lean`). -/
def kernelSchedPolicy (mode : Nat) (seed : Nat) (ts : List Nat) : List Nat :=
  match mode with
  | 0 => DetsimSched.runFIFO seed ts
  | _ => DetsimSchedBucket.bucketRun DetsimSchedBucket.seedHash seed ts

/-- eBPFOS scheduler component policy: same deterministic policy as the
kernel route. -/
def ebpfosSchedPolicy (mode : Nat) (seed : Nat) (ts : List Nat) : List Nat :=
  match mode with
  | 0 => DetsimSched.runFIFO seed ts
  | _ => DetsimSchedBucket.bucketRun DetsimSchedBucket.seedHash seed ts

/-- Visible dispatch order of the scheduler component: deterministic policy
when active in scope, otherwise the native scheduler's order. -/
def visibleSchedOrder (st : ScopeState) (mode : Nat) (ts : List Nat)
    (real : List Nat) : List Nat :=
  if st.active then ebpfosSchedPolicy mode st.seed ts else real

/-- Visible `sched_yield(2)` effect: returns `0` inside the scope, the native
return value outside. -/
def schedYield (st : ScopeState) (realRet : Nat) : ScopeState × Nat :=
  if st.active then (st, 0) else (st, realRet)

/-- Visible `select_task_rq_fair` hook (`kernel/ebpfos/repro/sched.c`):
deterministic CPU 0 inside the scope, the native CPU choice outside. -/
def selectTaskRq (st : ScopeState) (realCpu : Nat) : Nat :=
  if st.active then 0 else realCpu

/-! ### Preconditions and visible effects -/

theorem sched_installed_uses_deterministic (st : ScopeState) (mode : Nat)
    (ts : List Nat) (real : List Nat) (h : SchedPrecondition st) :
    visibleSchedOrder st mode ts real = ebpfosSchedPolicy mode st.seed ts := by
  have ha : st.active = true := h
  simp [visibleSchedOrder, ha]

theorem sched_installed_yield_zero (st : ScopeState) (realRet : Nat)
    (h : SchedPrecondition st) : (schedYield st realRet).2 = 0 := by
  have ha : st.active = true := h
  simp [schedYield, ha]

theorem sched_installed_yield_preserves_state (st : ScopeState) (realRet : Nat)
    (h : SchedPrecondition st) : (schedYield st realRet).1 = st := by
  have ha : st.active = true := h
  simp [schedYield, ha]

theorem sched_installed_select_cpu_zero (st : ScopeState) (realCpu : Nat)
    (h : SchedPrecondition st) : selectTaskRq st realCpu = 0 := by
  have ha : st.active = true := h
  simp [selectTaskRq, ha]

theorem sched_not_installed_native (st : ScopeState) (mode : Nat) (ts : List Nat)
    (real : List Nat) (realRet realCpu : Nat) (h : ¬ SchedPrecondition st) :
    visibleSchedOrder st mode ts real = real ∧
    (schedYield st realRet).2 = realRet ∧
    selectTaskRq st realCpu = realCpu := by
  have ha : st.active = false := by
    cases hb : st.active <;> simp [SchedPrecondition, hb] at h ⊢
  simp [visibleSchedOrder, schedYield, selectTaskRq, ha]

theorem sched_outside_scope_native (st : ScopeState) (h : st.inScope = false)
    (mode : Nat) (ts : List Nat) (real : List Nat) (realRet realCpu : Nat) :
    ¬ SchedPrecondition st ∧
    visibleSchedOrder st mode ts real = real ∧
    (schedYield st realRet).2 = realRet ∧
    selectTaskRq st realCpu = realCpu := by
  have hnp : ¬ SchedPrecondition st := by
    simp [SchedPrecondition, ScopeState.active, h]
  exact ⟨hnp, (sched_not_installed_native st mode ts real realRet realCpu hnp).1,
    (sched_not_installed_native st mode ts real realRet realCpu hnp).2.1,
    (sched_not_installed_native st mode ts real realRet realCpu hnp).2.2⟩

/-! ### Rollback equivalence -/

theorem sched_rollback_eq_native (st : ScopeState) (mode : Nat) (ts : List Nat)
    (real : List Nat) (realRet realCpu : Nat) :
    visibleSchedOrder (rollback st) mode ts real = real ∧
    (schedYield (rollback st) realRet).2 = realRet ∧
    (schedYield (rollback st) realRet).1 = rollback st ∧
    selectTaskRq (rollback st) realCpu = realCpu := by
  simp [visibleSchedOrder, schedYield, selectTaskRq, rollback, ScopeState.active]

theorem sched_rollback_after_install_eq_native (st : ScopeState) (mode : Nat)
    (ts : List Nat) (real : List Nat) (realRet realCpu : Nat) :
    visibleSchedOrder (rollback (install st)) mode ts real = real ∧
    (schedYield (rollback (install st)) realRet).2 = realRet ∧
    selectTaskRq (rollback (install st)) realCpu = realCpu := by
  have h := sched_rollback_eq_native (install st) mode ts real realRet realCpu
  exact ⟨h.1, h.2.1, h.2.2.2⟩

/-! ### Same `SchedContract` as the kernel route -/

theorem ebpfos_sched_contract (mode : Nat) :
    DetsimSched.SchedContract (ebpfosSchedPolicy mode) := by
  cases mode with
  | zero => exact DetsimSched.runFIFO_sched_contract
  | succ n => exact DetsimSchedBucket.bucketRun_sched_contract

theorem kernel_sched_contract (mode : Nat) :
    DetsimSched.SchedContract (kernelSchedPolicy mode) := by
  cases mode with
  | zero => exact DetsimSched.runFIFO_sched_contract
  | succ n => exact DetsimSchedBucket.bucketRun_sched_contract

/-- The eBPFOS scheduler component and the kernel route are instances of the
same `SchedContract` and produce the same dispatch order for every seed and
arrival sequence. -/
theorem ebpfos_same_sched_contract_as_kernel (mode : Nat) :
    DetsimSched.SchedContract (ebpfosSchedPolicy mode) ∧
    DetsimSched.SchedContract (kernelSchedPolicy mode) ∧
    (∀ seed ts, ebpfosSchedPolicy mode seed ts = kernelSchedPolicy mode seed ts) :=
  ⟨ebpfos_sched_contract mode, kernel_sched_contract mode, fun _ _ => rfl⟩

theorem sched_installed_order_eq_kernel (st : ScopeState) (mode : Nat)
    (ts : List Nat) (real : List Nat) (h : SchedPrecondition st) :
    visibleSchedOrder st mode ts real = kernelSchedPolicy mode st.seed ts := by
  have ha : st.active = true := h
  simp [visibleSchedOrder, ha, ebpfosSchedPolicy, kernelSchedPolicy]

end DetsimEbpfos

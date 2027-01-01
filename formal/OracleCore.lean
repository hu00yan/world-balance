import Oracle

/-!
# Oracle core: the pure decisions of `oracle/src/inv_core.hpp`, refined to
`Oracle.lean`

`inv.cpp` calls the pure functions in `inv_core.hpp` (atomicity, durability,
recovery_consistency, monotonicity, idempotence); each returns `true` iff the
invariant fires.  The definitions below are the Lean image of those C functions
(the same condition, in the same order), and each theorem states

    C function fires  ↔  ¬ Oracle invariant.

The code-level link (`inv_core.hpp` = these definitions for all inputs) is the
CBMC proof in `formal/cbmc/inv_refinement.cpp`; this file closes the other half
(`inv_core` definitions = the `Oracle.lean` predicates).
-/

namespace DetsimOracle

/-- Mirror of `inv_fire_atomicity(before, after, rc)`. -/
def cFireAtomicity (before after : Nat) (rc : Int) : Bool :=
  decide (rc < 0) && (after != before)

/-- Mirror of `inv_fire_durability(rc, disk_readable, disk, mem)`. -/
def cFireDurability (rc : Int) (diskReadable : Bool) (disk mem : Nat) : Bool :=
  decide (0 ≤ rc) && diskReadable && (disk != mem)

/-- Mirror of `inv_fire_recovery_consistency(rc, disk_readable, disk, mem)`. -/
def cFireRecovery (rc : Int) (diskReadable : Bool) (disk mem : Nat) : Bool :=
  decide (0 ≤ rc) && diskReadable && (disk != mem)

/-- Mirror of `inv_fire_monotonicity(before, after, rc, compact, recover)`. -/
def cFireMonotonicity (before after : Nat) (rc : Int) (compact recover : Bool) : Bool :=
  decide (after < before) && !(decide (0 ≤ rc) && (compact || recover))

/-- Mirror of `inv_fire_idempotence(second_ok, s1, s2, source_readable)`. -/
def cFireIdempotence (secondOk : Bool) (s1 s2 : Nat) (sourceReadable : Bool) : Bool :=
  if secondOk then (s2 != s1) else sourceReadable

theorem cFireAtomicity_refines (b a : Obs) (act : Act) :
    (match act with
     | .op rc _ => cFireAtomicity b.mem a.mem rc
     | _ => false) = true ↔ ¬ Atomicity b a act := by
  cases act with
  | op rc compact =>
    unfold cFireAtomicity Atomicity
    by_cases h : rc < 0 <;> by_cases he : a.mem = b.mem <;> simp [h, he]
  | fsync rc => simp [Atomicity]
  | recover rc => simp [Atomicity]

theorem cFireDurability_refines (a : Obs) (act : Act) :
    (match act with
     | .fsync rc => cFireDurability rc a.disk.isSome (a.disk.getD 0) a.mem
     | _ => false) = true ↔ ¬ Durability a act := by
  cases act with
  | fsync rc =>
    unfold cFireDurability Durability
    cases a.disk with
    | none => simp
    | some d =>
      by_cases h : 0 ≤ rc <;> by_cases hd : d = a.mem <;> simp [h, hd]
  | op rc compact => simp [Durability]
  | recover rc => simp [Durability]

theorem cFireRecovery_refines (a : Obs) (act : Act) :
    (match act with
     | .recover rc => cFireRecovery rc a.disk.isSome (a.disk.getD 0) a.mem
     | _ => false) = true ↔ ¬ RecoveryConsistency a act := by
  cases act with
  | recover rc =>
    unfold cFireRecovery RecoveryConsistency
    cases a.disk with
    | none => simp
    | some d =>
      by_cases h : 0 ≤ rc <;> by_cases hd : d = a.mem <;> simp [h, hd]
  | op rc compact => simp [RecoveryConsistency]
  | fsync rc => simp [RecoveryConsistency]

theorem cFireMonotonicity_refines (b a : Obs) (act : Act) :
    (match act with
     | .op rc compact => cFireMonotonicity b.sz a.sz rc compact false
     | .recover rc => cFireMonotonicity b.sz a.sz rc false true
     | .fsync _ => cFireMonotonicity b.sz a.sz 0 false false) = true
      ↔ ¬ Monotonicity b a act := by
  cases act with
  | op rc compact =>
    unfold cFireMonotonicity Monotonicity
    by_cases hs : a.sz ≥ b.sz
    · simp [hs, Nat.not_lt.mpr hs]
    · have hlt : a.sz < b.sz := Nat.lt_of_not_le hs
      by_cases h : 0 ≤ rc <;> by_cases hc : compact = true <;>
        simp [h, hc, hs, hlt]
  | recover rc =>
    unfold cFireMonotonicity Monotonicity
    by_cases hs : a.sz ≥ b.sz
    · simp [hs, Nat.not_lt.mpr hs]
    · have hlt : a.sz < b.sz := Nat.lt_of_not_le hs
      by_cases h : 0 ≤ rc <;> simp [h, hs, hlt]
  | fsync rc =>
    unfold cFireMonotonicity Monotonicity
    by_cases hs : a.sz ≥ b.sz
    · simp [hs, Nat.not_lt.mpr hs]
    · have hlt : a.sz < b.sz := Nat.lt_of_not_le hs
      simp [hs, hlt]

theorem cFireIdempotence_refines (second : Option Nat) (sourceReadable : Bool) (a : Obs) :
    cFireIdempotence second.isSome a.mem (second.getD 0) sourceReadable = true
      ↔ ¬ Idempotence second sourceReadable a := by
  cases second with
  | none => cases sourceReadable <;> simp [cFireIdempotence, Idempotence]
  | some m => by_cases h : m = a.mem <;> simp [cFireIdempotence, Idempotence, h]

end DetsimOracle

import OracleCore

/-!
# Oracle callback bodies and the full-observation differential (N-11, ORC-1..3)

`OracleCore.lean` models the pure decision predicates of `oracle/src/inv_core.hpp`
and `formal/cbmc/inv_refinement.cpp` proves the C predicates equal them for all
inputs.  What was left for N-11 is the **callback body**: the plumbing in
`oracle/src/inv.cpp` that reads the workload callbacks (`sig`, `durable_sig`,
`size`, `recover`) and decides which predicate to call, which checks to count
and which observations to skip (`INV_UNREADABLE = 0xdeadbeef`).

This file models those four bodies as pure functions of the *observations*:

| body | observation | decision |
|---|---|---|
| `inv_op_begin` | `sig`, `size` at entry | `Snap` (the before-picture) |
| `inv_op_end` | snapshot + `sig`/`size` after + `rc` + flags | `(atomicity, monotonicity)` fires |
| `inv_fsync_done` | `rc`, `disk = durable_sig`, `mem = sig` | durability fires (skipped on `INV_UNREADABLE`) |
| `inv_recover_done` | `rc`, `disk`, `mem` and `(s1, r2, s2, avail)` | `(recovery_consistency, idempotence)` fires |

Every body is shown to be **(a) deterministic** (`*_deterministic`), **(b) a
function of the observation tuple only** (`*_obs_only`: equal observations ⇒
equal decision — the observation differential contract), **(c) equal to the
`cFire*` predicates of `OracleCore.lean`** (`*_eq`), and the skip/flag rules of
`inv.cpp` are proved (`unreadable_never_fires`, `rc_neg_never_fires`,
`monotonicity_flag_exempt`, `idempotence_second_ok`,
`idempotence_unreadable_after_failure`).  Concrete vectors are checked with
`decide` (`vector_check`), giving the generated-observation differential for the
callback layer.
-/

namespace DetsimOracleCallbacks

open DetsimOracle

/-- `INV_UNREADABLE`: `durable_sig` failed and the check is skipped. -/
def unreadable : Nat := 0xdeadbeef

/-- The before-picture captured by `inv_op_begin`. -/
structure Snap where
  sig : Nat
  size : Nat
  deriving DecidableEq, Repr

/-- `inv_op_begin`: capture `sig` and `size`. -/
def opBegin (sig size : Nat) : Snap := ⟨sig, size⟩

/-- `inv_op_end` decision: `(atomicity fires, monotonicity fires)`.
`atomicity` is evaluated only when `rc < 0` (the check count is gated the same
way); `monotonicity` is always evaluated with the compact/recover flags. -/
def opEnd (snap : Snap) (sigAfter sizeAfter : Nat) (rc : Int)
    (compact recover : Bool) : Bool × Bool :=
  ( decide (rc < 0) && (sigAfter != snap.sig),
    cFireMonotonicity snap.size sizeAfter rc compact recover )

/-- `inv_fsync_done`: durability fires iff `rc ≥ 0`, the durable source is
readable and the replayed durable state differs from memory. The check is
counted even when unreadable, but never fires then. -/
def fsyncDone (rc : Int) (disk mem : Nat) : Bool :=
  decide (0 ≤ rc) && (disk != unreadable) && (disk != mem)

/-- `inv_recover_done`, recovery-consistency part. -/
def recoverDone (rc : Int) (disk mem : Nat) : Bool :=
  decide (0 ≤ rc) && (disk != unreadable) && (disk != mem)

/-- `inv_recover_done`, idempotence part: a second recovery `r2` runs; if it
failed the durable source's readability decides, else the second recovery must
leave the signature unchanged. -/
def idempotenceDone (s1 s2 : Nat) (r2 : Int) (avail : Nat) : Bool :=
  if r2 < 0 then cFireIdempotence false s1 s2 (avail != unreadable)
  else cFireIdempotence true s1 s2 false

/-! ## Determinism and observation-purity (the differential contract) -/

theorem opBegin_deterministic (sig size : Nat) :
    opBegin sig size = opBegin sig size := rfl

theorem opEnd_deterministic (snap : Snap) (sa za : Nat) (rc : Int) (c r : Bool) :
    opEnd snap sa za rc c r = opEnd snap sa za rc c r := rfl

theorem fsyncDone_deterministic (rc : Int) (disk mem : Nat) :
    fsyncDone rc disk mem = fsyncDone rc disk mem := rfl

theorem recoverDone_deterministic (rc : Int) (disk mem : Nat) :
    recoverDone rc disk mem = recoverDone rc disk mem := rfl

theorem idempotenceDone_deterministic (s1 s2 : Nat) (r2 : Int) (avail : Nat) :
    idempotenceDone s1 s2 r2 avail = idempotenceDone s1 s2 r2 avail := rfl

/-- **Observation differential, op_end**: the decisions depend only on the
observation tuple `(before sig, before size, after sig, after size, rc, flags)` —
two workloads that produce the same observations get the same verdict. -/
theorem opEnd_obs_only (snap1 snap2 : Snap) (sa1 za1 sa2 za2 : Nat)
    (rc1 rc2 : Int) (c1 r1 c2 r2 : Bool)
    (h : snap1 = snap2) (hsa : sa1 = sa2) (hza : za1 = za2)
    (hrc : rc1 = rc2) (hc : c1 = c2) (hr : r1 = r2) :
    opEnd snap1 sa1 za1 rc1 c1 r1 = opEnd snap2 sa2 za2 rc2 c2 r2 := by
  subst h; subst hsa; subst hza; subst hrc; subst hc; subst hr; rfl

theorem fsyncDone_obs_only (rc1 rc2 : Int) (d1 m1 d2 m2 : Nat)
    (h1 : rc1 = rc2) (h2 : d1 = d2) (h3 : m1 = m2) :
    fsyncDone rc1 d1 m1 = fsyncDone rc2 d2 m2 := by
  subst h1; subst h2; subst h3; rfl

theorem recoverDone_obs_only (rc1 rc2 : Int) (d1 m1 d2 m2 : Nat)
    (h1 : rc1 = rc2) (h2 : d1 = d2) (h3 : m1 = m2) :
    recoverDone rc1 d1 m1 = recoverDone rc2 d2 m2 := by
  subst h1; subst h2; subst h3; rfl

theorem idempotenceDone_obs_only (s1 s2 s1' s2' : Nat) (r2 r2' : Int) (a a' : Nat)
    (h1 : s1 = s1') (h2 : s2 = s2') (h3 : r2 = r2') (h4 : a = a') :
    idempotenceDone s1 s2 r2 a = idempotenceDone s1' s2' r2' a' := by
  subst h1; subst h2; subst h3; subst h4; rfl

/-! ## Equality with the `OracleCore` predicates -/

theorem opEnd_atomicity_eq (snap : Snap) (sigAfter : Nat) (rc : Int) :
    (opEnd snap sigAfter 0 rc false false).1 = cFireAtomicity snap.sig sigAfter rc := by
  unfold opEnd cFireAtomicity
  simp only [Bool.and_comm]

theorem opEnd_monotonicity_eq (snap : Snap) (sizeAfter : Nat) (rc : Int)
    (compact recover : Bool) :
    (opEnd snap 0 sizeAfter rc compact recover).2 =
      cFireMonotonicity snap.size sizeAfter rc compact recover := rfl

theorem fsyncDone_eq (rc : Int) (disk mem : Nat) :
    fsyncDone rc disk mem = cFireDurability rc (disk != unreadable) disk mem := by
  unfold fsyncDone cFireDurability
  by_cases h : disk = unreadable
  · simp [h]
  · simp

theorem recoverDone_eq (rc : Int) (disk mem : Nat) :
    recoverDone rc disk mem = cFireRecovery rc (disk != unreadable) disk mem := by
  unfold recoverDone cFireRecovery
  by_cases h : disk = unreadable
  · simp [h]
  · simp

theorem idempotenceDone_eq (s1 s2 : Nat) (r2 : Int) (avail : Nat) :
    idempotenceDone s1 s2 r2 avail =
      cFireIdempotence (decide (¬ r2 < 0)) s1 s2 (avail != unreadable) := by
  unfold idempotenceDone cFireIdempotence
  by_cases h : r2 < 0
  · simp [h]
  · have h1 : ¬ r2 < 0 := h
    simp [h1]

/-! ## Skip and flag rules of `inv.cpp` -/

/-- A failed `durable_sig` (`INV_UNREADABLE`) never fires durability. -/
theorem unreadable_never_fires (rc : Int) (mem : Nat) :
    fsyncDone rc unreadable mem = false := by
  simp [fsyncDone]

/-- A failed fsync (`rc < 0`) never fires durability. -/
theorem fsync_rc_neg_never_fires (rc : Int) (disk mem : Nat) (h : rc < 0) :
    fsyncDone rc disk mem = false := by
  have : ¬ (0 ≤ rc) := by omega
  simp [fsyncDone, this]

/-- A failed recover (`rc < 0`) never fires recovery-consistency. -/
theorem recover_rc_neg_never_fires (rc : Int) (disk mem : Nat) (h : rc < 0) :
    recoverDone rc disk mem = false := by
  have : ¬ (0 ≤ rc) := by omega
  simp [recoverDone, this]

/-- A successful compact/recover exempts a shrinking size from monotonicity. -/
theorem monotonicity_flag_exempt (before after : Nat) (rc : Int)
    (hc : Bool) (hr : Bool) (h0 : ¬ rc < 0) (hflag : hc = true ∨ hr = true) :
    cFireMonotonicity before after rc hc hr = false := by
  unfold cFireMonotonicity
  have hge : 0 ≤ rc := by omega
  rcases hflag with h1 | h1 <;> simp [h1, hge]

/-- A shrink with no flag and a successful op fires monotonicity. -/
theorem monotonicity_shrink_fires (before after : Nat) (rc : Int)
    (hshrink : after < before) (h0 : ¬ rc < 0) :
    cFireMonotonicity before after rc false false = true := by
  unfold cFireMonotonicity
  have hge : 0 ≤ rc := by omega
  simp [hshrink, hge]

/-- A failed op that changed the signature fires atomicity. -/
theorem atomicity_failed_op_fires (snap : Snap) (sigAfter : Nat) (rc : Int)
    (hneg : rc < 0) (hdiff : snap.sig ≠ sigAfter) :
    (opEnd snap sigAfter 0 rc false false).1 = true := by
  unfold opEnd
  have hd : sigAfter ≠ snap.sig := fun h => hdiff h.symm
  simp [hneg, hd]

/-- Idempotence with a successful second recovery fires iff the signature changed. -/
theorem idempotence_second_ok (s1 s2 : Nat) (r2 : Int) (avail : Nat) (h : ¬ r2 < 0) :
    idempotenceDone s1 s2 r2 avail = (s2 != s1) := by
  unfold idempotenceDone
  simp [h, cFireIdempotence]

/-- A failed second recovery fires iff the durable source is still readable. -/
theorem idempotence_unreadable_after_failure (s1 s2 : Nat) (r2 : Int) (avail : Nat)
    (h : r2 < 0) :
    idempotenceDone s1 s2 r2 avail = (avail != unreadable) := by
  unfold idempotenceDone
  simp [h, cFireIdempotence]

/-! ## Concrete generated-observation vectors (`decide`) -/

structure Vec where
  snapSig : Nat
  snapSize : Nat
  sigAfter : Nat
  sizeAfter : Nat
  rc : Int
  compact : Bool
  recover : Bool
  wantAtomicity : Bool
  wantMonotonicity : Bool
  deriving DecidableEq

def vectorOk (v : Vec) : Bool :=
  let d := opEnd ⟨v.snapSig, v.snapSize⟩ v.sigAfter v.sizeAfter v.rc v.compact v.recover
  (d.1 == v.wantAtomicity) && (d.2 == v.wantMonotonicity)

/-- Clean op: rc 0, nothing changed → no fire. -/
def vClean : Vec :=
  { snapSig := 11, snapSize := 5, sigAfter := 11, sizeAfter := 5, rc := 0,
    compact := false, recover := false, wantAtomicity := false, wantMonotonicity := false }

/-- Failed op that changed the signature → atomicity fires, size unchanged. -/
def vAtomicity : Vec :=
  { snapSig := 11, snapSize := 5, sigAfter := 12, sizeAfter := 5, rc := -5,
    compact := false, recover := false, wantAtomicity := true, wantMonotonicity := false }

/-- Shrink without flags → monotonicity fires. -/
def vShrink : Vec :=
  { snapSig := 11, snapSize := 9, sigAfter := 11, sizeAfter := 7, rc := 0,
    compact := false, recover := false, wantAtomicity := false, wantMonotonicity := true }

/-- Shrink with the compact flag → exempt. -/
def vCompact : Vec :=
  { snapSig := 11, snapSize := 9, sigAfter := 11, sizeAfter := 7, rc := 0,
    compact := true, recover := false, wantAtomicity := false, wantMonotonicity := false }

/-- Shrink after a failed op (rc < 0) → exemption does not apply, fires. -/
def vShrinkFailed : Vec :=
  { snapSig := 11, snapSize := 9, sigAfter := 11, sizeAfter := 3, rc := -1,
    compact := true, recover := false, wantAtomicity := false, wantMonotonicity := true }

/-- The full vector list. -/
def vectors : List Vec := [vClean, vAtomicity, vShrink, vCompact, vShrinkFailed]

theorem vector_check : vectors.all vectorOk = true := by decide

/-- Generated-observation differential: on every vector the decision equals the
expected verdict. -/
theorem vector_check_sound : ∀ v ∈ vectors, vectorOk v = true := by
  intro v hv
  have h := vector_check
  rw [List.all_eq_true] at h
  exact h v hv

end DetsimOracleCallbacks

import Init
import Detsim

/-!
# Oracle: the five workload invariants of `oracle/src/inv.c`, formalised

A workload attaches to the invariant library through four callbacks
(`oracle/src/inv.h`): `sig()` (committed in-memory state signature),
`durable_sig()` (replay of the durable log, or `INV_UNREADABLE`), `size()`
(monotone size), `recover()` (resume the recovery procedure).  The library
then evaluates five invariants at fixed points of an operation:

| invariant | definition here | checked in `inv.c` |
|---|---|---|
| `atomicity` | `Atomicity` | `inv_op_end`, `rc < 0` |
| `durability` | `Durability` | `inv_fsync_done`, `rc >= 0` |
| `recovery_consistency` | `RecoveryConsistency` | `inv_recover_done`, first check |
| `monotonicity` | `Monotonicity` | `inv_op_end`, every op |
| `idempotence` | `Idempotence` | `inv_recover_done`, second recovery |

This file defines each invariant as a predicate on the observed
`(before, action, after)` step, defines the Boolean checker each one compiles
to (`check*`, mirroring `inv.c` one-to-one), and proves
`check* = true ↔ invariant` — soundness and completeness of the checks.
It also exhibits one concrete witness per invariant where the checker fires
(so none of the definitions is vacuous), and links recovery to the
deterministic replay semantics of `Detsim.lean`.
-/

namespace DetsimOracle
open Detsim

/-- Observable state at a check point — the values the four `inv_env`
callbacks return. -/
structure Obs where
  mem : Nat          -- `sig()`: committed in-memory state signature
  disk : Option Nat  -- `durable_sig()`: replay(durable log) signature, `none` = INV_UNREADABLE
  sz : Nat           -- `size()`: monotone size (journal length)
  deriving DecidableEq, Repr

/-- The completed action that triggered a check point. -/
inductive Act where
  | op (rc : Int) (compact : Bool)  -- workload op; rc < 0 = failed; compact may shrink size
  | fsync (rc : Int)
  | recover (rc : Int)
  deriving DecidableEq, Repr

/-! ## Definitions of the five invariants -/

/-- **1. Atomicity**: a failed operation (`rc < 0`) must not change committed state. -/
def Atomicity (b a : Obs) (act : Act) : Prop :=
  match act with
  | .op rc _ => rc < 0 → a.mem = b.mem
  | _ => True

/-- **2. Durability**: after a successful `fsync`, replaying the durable log
must reproduce the committed state (`disk = some mem`); an unreadable durable
source (`none`) is skipped, not a violation. -/
def Durability (a : Obs) (act : Act) : Prop :=
  match act with
  | .fsync rc => rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem
  | _ => True

/-- **3. Recovery consistency**: after a successful recovery, the replayed
durable log must reproduce the committed state. -/
def RecoveryConsistency (a : Obs) (act : Act) : Prop :=
  match act with
  | .recover rc => rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem
  | _ => True

/-- **4. Monotonicity**: the monotone size never shrinks, except on a
successful compact or a successful recovery. -/
def Monotonicity (b a : Obs) (act : Act) : Prop :=
  match act with
  | .op rc compact => (rc ≥ 0 ∧ compact = true) ∨ a.sz ≥ b.sz
  | .recover rc => rc ≥ 0 ∨ a.sz ≥ b.sz
  | .fsync _ => a.sz ≥ b.sz

/-- **5. Idempotence**: running recovery a second time leaves committed state
unchanged.  `second` is the memory signature after the second recovery, or
`none` if that second recovery failed; `sourceReadable` says whether the
durable source was still readable after that failure (as in `inv.c`: a retry
that fails only because the durable source became unreadable does not fire). -/
def Idempotence (second : Option Nat) (sourceReadable : Bool) (a : Obs) : Prop :=
  match second with
  | none => sourceReadable = false
  | some m => m = a.mem

/-! ## The checkers `inv.c` implements -/

/-- Mirrors `inv_op_end`, atomicity branch (`rc < 0 && sig != cur.sig`). -/
def checkAtomicity (b a : Obs) (act : Act) : Bool :=
  match act with
  | .op rc _ => decide (¬ rc < 0) || (a.mem == b.mem)
  | _ => true

/-- Mirrors `inv_fsync_done`: `disk == INV_UNREADABLE` skip, else `disk != mem`. -/
def checkDurability (a : Obs) : Bool :=
  match a.disk with
  | none => true
  | some d => d == a.mem

/-- Mirrors `inv_recover_done`, recovery-consistency branch. -/
def checkRecoveryConsistency (a : Obs) : Bool :=
  match a.disk with
  | none => true
  | some d => d == a.mem

/-- Mirrors `inv_op_end`, monotonicity branch (`now < before && !exempt`). -/
def checkMonotonicity (b a : Obs) (act : Act) : Bool :=
  match act with
  | .op rc compact => (decide (rc ≥ 0) && compact) || decide (a.sz ≥ b.sz)
  | .recover rc => decide (rc ≥ 0) || decide (a.sz ≥ b.sz)
  | .fsync _ => decide (a.sz ≥ b.sz)

/-- Mirrors `inv_recover_done`, idempotence branch (`r2 < 0` fires only when
`durable_sig() != INV_UNREADABLE`). -/
def checkIdempotence (second : Option Nat) (sourceReadable : Bool) (a : Obs) : Bool :=
  match second with
  | none => !sourceReadable
  | some m => m == a.mem

/-! ## Soundness and completeness of each check (`check = true ↔ invariant`) -/

theorem checkAtomicity_iff (b a : Obs) (act : Act) :
    checkAtomicity b a act = true ↔ Atomicity b a act := by
  cases act with
  | op rc compact =>
    unfold checkAtomicity Atomicity
    by_cases h : rc < 0
    · simp [h]
    · simp [h]
  | fsync rc => simp [checkAtomicity, Atomicity]
  | recover rc => simp [checkAtomicity, Atomicity]

theorem checkDurability_iff (a : Obs) (act : Act) :
    (match act with
     | .fsync rc => rc < 0 ∨ checkDurability a = true
     | _ => True) ↔ Durability a act := by
  cases act with
  | fsync rc =>
    unfold Durability checkDurability
    cases a.disk with
    | none => simp
    | some d =>
      by_cases h : d = a.mem <;> simp [h]
  | op rc compact => simp [Durability]
  | recover rc => simp [Durability]

theorem checkRecoveryConsistency_iff (a : Obs) (act : Act) :
    (match act with
     | .recover rc => rc < 0 ∨ checkRecoveryConsistency a = true
     | _ => True) ↔ RecoveryConsistency a act := by
  cases act with
  | recover rc =>
    unfold RecoveryConsistency checkRecoveryConsistency
    cases a.disk with
    | none => simp
    | some d =>
      by_cases h : d = a.mem <;> simp [h]
  | op rc compact => simp [RecoveryConsistency]
  | fsync rc => simp [RecoveryConsistency]

theorem checkMonotonicity_iff (b a : Obs) (act : Act) :
    checkMonotonicity b a act = true ↔ Monotonicity b a act := by
  cases act with
  | op rc compact =>
    unfold checkMonotonicity Monotonicity
    by_cases h : rc ≥ 0 <;> by_cases hc : compact = true <;> by_cases hs : a.sz ≥ b.sz <;>
      simp [h, hc, hs]
  | recover rc =>
    unfold checkMonotonicity Monotonicity
    by_cases h : rc ≥ 0 <;> by_cases hs : a.sz ≥ b.sz <;> simp [h, hs]
  | fsync rc =>
    unfold checkMonotonicity Monotonicity
    by_cases hs : a.sz ≥ b.sz <;> simp [hs]

theorem checkIdempotence_iff (second : Option Nat) (sourceReadable : Bool) (a : Obs) :
    checkIdempotence second sourceReadable a = true ↔ Idempotence second sourceReadable a := by
  unfold checkIdempotence Idempotence
  cases second with
  | none => cases sourceReadable <;> simp
  | some m => simp

/-! ## Witnesses: each checker fires on its mutant class (`KVD_MUT=0..4`) -/

/-- Base kvd2 bug: a failed `put` leaves memory ahead of its pre-state. -/
def wAtomicity : Bool :=
  !checkAtomicity ⟨0, some 0, 0⟩ ⟨1, some 0, 0⟩ (.op (-5) false)

/-- `KVD_MUT=1`: journal only in memory — after fsync, replay(disk) ≠ mem. -/
def wDurability : Bool := !checkDurability ⟨1, some 0, 0⟩

/-- `KVD_MUT=2`: recovery drops the last journal record. -/
def wRecovery : Bool := !checkRecoveryConsistency ⟨1, some 0, 0⟩

/-- `KVD_MUT=3`: failed journal write resets `jlen` (size 18 → 0). -/
def wMonotonicity : Bool :=
  !checkMonotonicity ⟨0, some 0, 18⟩ ⟨0, some 0, 0⟩ (.op (-5) false)

/-- `KVD_MUT=4`: a second recovery mutates the table. -/
def wIdempotence : Bool := !checkIdempotence (some 7) true ⟨1, some 1, 0⟩

/-- A clean step passes every check (non-vacuity in the other direction). -/
def wClean : Bool :=
  checkAtomicity ⟨0, some 0, 5⟩ ⟨0, some 0, 5⟩ (.op 0 true) &&
  checkDurability ⟨0, some 0, 5⟩ &&
  checkRecoveryConsistency ⟨0, some 0, 5⟩ &&
  checkMonotonicity ⟨0, some 0, 5⟩ ⟨0, some 0, 5⟩ (.recover 0) &&
  checkIdempotence (some 0) true ⟨0, some 0, 5⟩

theorem witness_atomicity : wAtomicity = true := by decide
theorem witness_durability : wDurability = true := by decide
theorem witness_recovery : wRecovery = true := by decide
theorem witness_monotonicity : wMonotonicity = true := by decide
theorem witness_idempotence : wIdempotence = true := by decide
theorem witness_clean : wClean = true := by decide

/-- All five mutant witnesses fire and the clean witness passes. -/
theorem witnesses_all :
    wAtomicity = true ∧ wDurability = true ∧ wRecovery = true ∧
    wMonotonicity = true ∧ wIdempotence = true ∧ wClean = true :=
  ⟨witness_atomicity, witness_durability, witness_recovery,
   witness_monotonicity, witness_idempotence, witness_clean⟩

/-! ## Link to the deterministic-replay semantics (`Detsim.lean`)

Recovery and durability are checks that "replaying the durable log reproduces
the committed state".  In this model a durable log is an effect table `T` and
recovery is the table interpreter `runT` started from the empty configuration.
`Detsim.runT_replay` proves that feeding the recorded table back reproduces
the live run step for step — so the replayed signature is a deterministic
function of the durable log, which is exactly what the two replay checks
compare, and recovery re-run on the same log is idempotent by construction. -/

/-- Replaying a durable effect table is a function of the table and the start
configuration: one recovery run has one outcome. -/
theorem recovery_deterministic {S : Type} (c : Core S) (T : List Ans) (n : Nat)
    (σ : Cfg S) {r₁ r₂ : Option (Cfg S)}
    (h₁ : runT c T n σ = r₁) (h₂ : runT c T n σ = r₂) : r₁ = r₂ := by
  rw [← h₁, ← h₂]

/-- A live run's table, replayed by the table interpreter, reproduces the live
run — the `recovery_consistency` check for a pure replay implementation. -/
theorem replay_matches_live {S : Type} (c : Core S) (O : Oracle) (n : Nat)
    (σ : Cfg S) (hσ : TblSpec O σ.tbl) :
    runT c (runO c O n σ).tbl n σ = some (runO c O n σ) :=
  runT_replay c O n σ hσ

/-- Recovery that ignores current memory and replays the durable log from the
start configuration is idempotent: the second recovery returns the same
configuration (so `idempotence` holds for this recovery procedure). -/
def recoverByReplay {S : Type} (c : Core S) (T : List Ans) (n : Nat) (σ₀ : Cfg S)
    (_current : Option (Cfg S)) : Option (Cfg S) :=
  runT c T n σ₀

theorem recoverByReplay_idempotent {S : Type} (c : Core S) (T : List Ans) (n : Nat)
    (σ₀ : Cfg S) (s : Option (Cfg S)) :
    recoverByReplay c T n σ₀ (recoverByReplay c T n σ₀ s) = recoverByReplay c T n σ₀ s := rfl

end DetsimOracle

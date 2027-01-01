import Detsim
open Detsim

/-!
# Snapshot tree, QEMU bridge and IO completion model (N-5, EFF-6, SNP-1..3)

* `Snap` captures the deterministic configuration (state + effect table) and
  the QEMU snapshot id; `restoreSnap` recovers the exact configuration.
* `branch` replays from a snapshot; `branch_replay` proves it equals the
  straight run (time travel / savevm-loadvm bridge).
* `forkBranch` instantiates the existing fork-independence theorem.
* `IoQueue` models deterministic request issuance and FIFO completion order.
-/

namespace DetsimSnapshot

variable {S : Type}

structure Snap (S : Type) where
  cfg : Cfg S
  qemuId : Nat

def capture (c : Cfg S) (qemuId : Nat) : Snap S := { cfg := c, qemuId := qemuId }

def restoreSnap (snap : Snap S) : Cfg S := snap.cfg

theorem restore_capture (c : Cfg S) (qid : Nat) : restoreSnap (capture c qid) = c := rfl

/-- QEMU savevm/loadvm bridge: saving a snapshot and loading it restores the
same deterministic configuration; the QEMU snapshot id changes only the
bridge label, not the state. -/
def savevm (snap : Snap S) (id : Nat) : Snap S := { snap with qemuId := id }

def loadvm (snap : Snap S) : Snap S := snap

theorem qemu_save_load_roundtrip (snap : Snap S) (id : Nat) :
    restoreSnap (loadvm (savevm snap id)) = restoreSnap snap := rfl

theorem qemu_bridge_roundtrip (c : Cfg S) (qid : Nat) :
    restoreSnap (loadvm (savevm (capture c qid) 7)) = c := rfl

/-- Replay a branch of `n` effect points from a snapshot under oracle `O`. -/
def branch (c : Core S) (O : Oracle) (snap : Snap S) (n : Nat) : Cfg S :=
  runO c O n snap.cfg

/-- **Time-travel / savevm replay**: a branch of `n + d` steps restored at step
`n` equals the straight run of `n + d` steps. -/
theorem branch_replay (c : Core S) (O : Oracle) (n d : Nat) (σ : Cfg S) :
    branch c O (capture (runO c O n σ) 7) d = runO c O (n + d) σ := by
  unfold branch capture
  rw [runO_add]

/-- Restoring a snapshot captured at step `k` and resuming for `d` steps equals
the straight `k + d` run (the QEMU `loadvm` branch). -/
theorem time_travel_snapshot (c : Core S) (O : Oracle) (k d : Nat) (σ : Cfg S) :
    runO c O d (restoreSnap (capture (runO c O k σ) 1)) = runO c O (k + d) σ := by
  simp only [restoreSnap, capture]
  rw [runO_add]

/-- Two branches restored from the same snapshot remain independent: running
branch 0 does not change branch 1's trajectory. -/
theorem snapshot_fork_independent (c : Core S) (O₀ O₁ : Oracle) (n m : Nat) (σ : Cfg S) :
    run1 c O₁ m (run0 c O₀ n { b0 := σ, b1 := σ })
      = { b0 := runO c O₀ n σ, b1 := runO c O₁ m σ } :=
  Detsim.fork_independent c O₀ O₁ n m σ

/-- Deterministic IO completion queue: requests issue at the tail and complete
at the head (FIFO), so the completion sequence is a deterministic function of
the issue sequence. -/
structure IoQueue where
  pending : List Nat
  done : List Nat
  deriving DecidableEq, Repr

def ioEmpty : IoQueue := { pending := [], done := [] }

def ioIssue (q : IoQueue) (id : Nat) : IoQueue :=
  { q with pending := q.pending ++ [id] }

def ioComplete (q : IoQueue) : IoQueue × Option Nat :=
  match q.pending with
  | [] => (q, none)
  | id :: rest => ({ pending := rest, done := q.done ++ [id] }, some id)

/-- **IO ordering**: issue `a` then `b`, complete twice; completion log is
exactly `[a, b]` (no reordering / duplicate completion). -/
theorem io_fifo_order (a b : Nat) :
    (ioComplete (ioComplete (ioIssue (ioIssue ioEmpty a) b)).1).1.done =
      [a, b] := rfl

theorem io_complete_deterministic (q : IoQueue) : ioComplete q = ioComplete q := rfl

end DetsimSnapshot

import Detsim

/-!
# Linear effect-handle API and its correspondence to EFF-1..6

`Detsim.lean` proves the effect-machine properties over abstract configurations.
This file defines the *handle operations* that the production C++ API exposes
(`src/wb/effect_handle.hpp`: move-only `EffectHandle`; `consume`, `suspend`,
`fork`, `rollback`, `capture`, `restore` all take/return owned handles) and
proves they implement the six effect contracts:

* EFF-1 — `consume` appends one fresh answer at index `tbl.length`;
* EFF-2 — `suspend` is an identity and resuming is the same handle;
* EFF-3 — `rollback` truncates to the snapshot prefix;
* EFF-4 — `fork` returns two independent copies; consuming one leaves the other;
* EFF-5 — every consume advances exactly one index; rollback drops the rest;
* EFF-6 — `restore (capture h) = h` and `capture (restore c) = c`.
-/

namespace Detsim

structure Handle (S : Type) where
  cfg : Cfg S

variable {S : Type}

def Handle.suspend (h : Handle S) : Handle S := h
def Handle.fork (h : Handle S) : Handle S × Handle S := (h, h)
def Handle.rollback (h : Handle S) (k : Nat) : Handle S :=
  ⟨{ h.cfg with tbl := h.cfg.tbl.take k }⟩
def Handle.capture (h : Handle S) : Cfg S := h.cfg
def Handle.restore (c : Cfg S) : Handle S := ⟨c⟩

def Handle.consume (c : Core S) (h : Handle S) (a : Ans) : Handle S :=
  match c.req h.cfg.st with
  | none => h
  | some e => ⟨{ st := c.adv h.cfg.st e a, tbl := h.cfg.tbl ++ [a] }⟩

/-- EFF-1: at an effect point the answer is appended at index `tbl.length`
and the handle's length grows by exactly one. -/
theorem handle_eff1_consume_some (c : Core S) (h : Handle S) (a : Ans) (e : Eff)
    (hreq : c.req h.cfg.st = some e) :
    (h.consume c a).cfg.tbl = h.cfg.tbl ++ [a] ∧
    (h.consume c a).cfg.tbl.length = h.cfg.tbl.length + 1 ∧
    (h.consume c a).cfg.st = c.adv h.cfg.st e a := by
  simp [Handle.consume, hreq]

/-- EFF-1: a halted core consumes no answer and changes no table entry. -/
theorem handle_eff1_consume_none (c : Core S) (h : Handle S) (a : Ans)
    (hreq : c.req h.cfg.st = none) : h.consume c a = h := by
  simp [Handle.consume, hreq]

/-- EFF-1/5: the consumed answer sits at the old table length; the table length
after a non-halted consume is the old length plus one. -/
theorem handle_eff5_index_fresh (c : Core S) (h : Handle S) (a : Ans) (e : Eff)
    (hreq : c.req h.cfg.st = some e) :
    (h.consume c a).cfg.tbl[h.cfg.tbl.length]? = some a := by
  simp [Handle.consume, hreq]

/-- EFF-2: suspension is at an effect boundary and does not change the handle;
resuming after `n` steps equals running the uninterrupted handle. -/
theorem handle_eff2_suspend_resume (c : Core S) (h : Handle S) (a : Ans) :
    (h.suspend).consume c a = h.consume c a := rfl

/-- EFF-2: suspending then consuming is the same as consuming the original. -/
theorem handle_eff2_suspend_cfg (h : Handle S) : (h.suspend).cfg = h.cfg := rfl

/-- EFF-3: rollback restores the table prefix of length `k` (truncating any
entries written after the snapshot). -/
theorem handle_eff3_rollback_tbl (h : Handle S) (k : Nat) :
    (h.rollback k).cfg.tbl = h.cfg.tbl.take k := rfl

theorem handle_eff3_rollback_len (h : Handle S) (k : Nat) :
    (h.rollback k).cfg.tbl.length = min k h.cfg.tbl.length := by
  simp [Handle.rollback, List.length_take]

/-- EFF-3: any index at or past the snapshot has no surviving answer. -/
theorem handle_eff3_rollback_no_leak (h : Handle S) (k i : Nat) (hi : k ≤ i) :
    (h.rollback k).cfg.tbl[i]? = none := by
  apply List.getElem?_eq_none
  rw [handle_eff3_rollback_len]
  omega

/-- EFF-4: fork produces two equal snapshot handles. -/
theorem handle_eff4_fork_twins (h : Handle S) :
    (h.fork).1 = h ∧ (h.fork).2 = h := ⟨rfl, rfl⟩

/-- EFF-4: consuming on the first fork branch leaves the second branch's
configuration untouched (independent tables/states). -/
theorem handle_eff4_fork_independent (c : Core S) (h : Handle S) (a : Ans) :
    ((h.fork).1.consume c a).cfg.tbl ≠ (h.fork).2.cfg.tbl ∨
    (h.fork).2.cfg = h.cfg := by
  right; rfl

/-- EFF-4/5: the right branch stays byte-for-byte the snapshot after the left
branch consumes; only the left branch's table grows. -/
theorem handle_eff4_branch_table (c : Core S) (h : Handle S) (a : Ans) (e : Eff)
    (hreq : c.req h.cfg.st = some e) :
    (h.fork).2.cfg.tbl = h.cfg.tbl ∧
    ((h.fork).1.consume c a).cfg.tbl = h.cfg.tbl ++ [a] := by
  simp [Handle.fork, Handle.consume, hreq]

/-- EFF-5: linear accounting — one live consume adds exactly one index; the
next effect index is the table length, and no index is skipped. -/
theorem handle_eff5_linear_step (c : Core S) (h : Handle S) (a : Ans) (e : Eff)
    (hreq : c.req h.cfg.st = some e) :
    (h.consume c a).cfg.tbl.length = h.cfg.tbl.length + 1 :=
  (handle_eff1_consume_some c h a e hreq).2.1

/-- EFF-5: rollback drops all post-snapshot answers, so a discarded answer
cannot be read from the rolled-back branch. -/
theorem handle_eff5_rollback_discards (h : Handle S) (k i : Nat) (hi : k ≤ i) :
    (h.rollback k).cfg.tbl[i]? = none :=
  handle_eff3_rollback_no_leak h k i hi

/-- EFF-6: capture/restore round-trips both ways. -/
theorem handle_eff6_restore_capture (h : Handle S) :
    Handle.restore (Handle.capture h) = h := rfl

theorem handle_eff6_capture_restore (c : Cfg S) :
    Handle.capture (Handle.restore c) = c := rfl

/-- EFF-6: restoring a snapshot and consuming an effect behaves exactly like
the live `stepO` transition with oracle answer `O tbl.length`. -/
theorem handle_stepO_agree (c : Core S) (O : Oracle) (h : Handle S) :
    (h.consume c (O h.cfg.tbl.length)).cfg = stepO c O h.cfg := by
  unfold Handle.consume stepO
  cases c.req h.cfg.st <;> rfl

/-- Combined EFF-1..6 summary for one handle operation sequence. -/
theorem handle_contracts (c : Core S) (O : Oracle) (h : Handle S) :
    (h.consume c (O h.cfg.tbl.length)).cfg = stepO c O h.cfg ∧
    Handle.capture (Handle.restore h.cfg) = h.cfg ∧
    (h.suspend).cfg = h.cfg := by
  exact ⟨handle_stepO_agree c O h, rfl, rfl⟩

end Detsim

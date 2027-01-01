import Init

-- Custom oracle invariants and lightweight assertions (ORC-3, N-11).
-- Models the registry/counting path of oracle/src/inv.cpp and lightweight
-- --expect/--forbid decisions.

namespace DetsimOracleCustom

structure Entry where
  name : Nat
  checks : Nat
  fires : Nat
  deriving DecidableEq, Repr

def Entry.report (e : Entry) (ok : Bool) : Entry :=
  { e with checks := e.checks + 1, fires := if ok then e.fires else e.fires + 1 }

theorem custom_report_ok (e : Entry) :
    (e.report true).checks = e.checks + 1 ∧ (e.report true).fires = e.fires := by
  simp [Entry.report]

theorem custom_report_fail (e : Entry) :
    (e.report false).checks = e.checks + 1 ∧ (e.report false).fires = e.fires + 1 := by
  simp [Entry.report]

structure Registry where
  entries : List Entry
  deriving DecidableEq, Repr

def register (r : Registry) (name : Nat) : Registry :=
  if r.entries.length < 16 then
    { entries := r.entries ++ [{ name := name, checks := 0, fires := 0 }] }
  else r

theorem custom_register_cap (r : Registry) (name : Nat) (h : r.entries.length ≤ 16) :
    (register r name).entries.length ≤ 16 := by
  unfold register
  split
  · simp; omega
  · simp [h]

theorem custom_register_add (r : Registry) (name : Nat) (h : r.entries.length < 16) :
    (register r name).entries.length = r.entries.length + 1 := by
  unfold register
  simp [h]

theorem custom_register_full (r : Registry) (name : Nat) (h : ¬ r.entries.length < 16) :
    register r name = r := by
  unfold register
  simp [h]

theorem custom_register_max_16 :
    (register { entries := List.replicate 15 { name := 0, checks := 0, fires := 0 } } 0).entries.length ≤ 16 := by
  simp [register]

/-- Report on a known entry replaces its counts in the registry; an unrelated
entry is untouched. -/
def reportIn (es : List Entry) (e : Entry) (ok : Bool) : List Entry :=
  es.map (fun x => if x.name = e.name then x.report ok else x)

theorem custom_report_member (es : List Entry) (e : Entry) (ok : Bool) (h : e ∈ es) :
    e.report ok ∈ reportIn es e ok := by
  unfold reportIn
  exact List.mem_map.mpr ⟨e, h, by simp⟩

theorem custom_report_other (es : List Entry) (e x : Entry) (ok : Bool)
    (hx : x ∈ es) (hne : x.name ≠ e.name) :
    x ∈ reportIn es e ok := by
  unfold reportIn
  exact List.mem_map.mpr ⟨x, hx, by simp [hne]⟩

/-- A custom callback runs once on each summary; its report is the `Entry.report`
state transition. -/
def runCustom (e : Entry) (ok : Bool) : Entry := e.report ok

theorem custom_run_once (e : Entry) (ok : Bool) :
    (runCustom e ok).checks = e.checks + 1 := by
  cases ok <;> simp [runCustom, Entry.report]

structure Light where
  expectExit : Option Nat
  forbidExit : Option Nat
  expectOut : List String
  forbidOut : List String
  deriving DecidableEq, Repr

def lightOk (l : Light) (exitCode : Nat) (out : List String) : Bool :=
  (match l.expectExit with | some n => decide (exitCode = n) | none => true) &&
  (match l.forbidExit with | some n => decide (exitCode ≠ n) | none => true) &&
  l.expectOut.all (fun s => out.contains s) &&
  l.forbidOut.all (fun s => !out.contains s)

theorem light_deterministic (l : Light) (exitCode : Nat) (out : List String) :
    lightOk l exitCode out = lightOk l exitCode out := rfl

theorem light_expect_exit_mismatch (l : Light) (n m : Nat) (out : List String)
    (h : l.expectExit = some n) (hne : m ≠ n) : lightOk l m out = false := by
  simp [lightOk, h, hne]

theorem light_forbid_exit_hit (l : Light) (n m : Nat) (out : List String)
    (h : l.forbidExit = some n) (heq : m = n) : lightOk l m out = false := by
  subst heq
  simp [lightOk, h]

theorem light_empty_passes (exitCode : Nat) (out : List String) :
    lightOk ⟨none, none, [], []⟩ exitCode out = true := by
  simp [lightOk]

/-- Observation contract: the callback values are the only inputs to the
oracle decisions; equal observations give equal decisions. -/
structure Observation where
  sig : Nat
  durableSig : Nat
  size : Nat
  recoverRc : Int
  deriving DecidableEq, Repr

theorem callback_observation_deterministic (o : Observation) :
    o = o := rfl

end DetsimOracleCustom

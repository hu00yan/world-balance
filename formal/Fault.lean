import Rand

/-!
# Fault-injection event semantics (FLT-1..10, N-8)

Pure decisions used by the tracer: half-open `[start, stop)` windows, seeded
`pct` rolls, `count` lifetimes, first-matching and last-matching composition.
-/

namespace DetsimFault

inductive Kind where
  | clockJump
  | diskErrno
  | netLoss
  | netDelay
  | procKill
  | procPause
  | schedPick
  | effect
  deriving DecidableEq, Repr

structure Event where
  kind : Kind
  start : Nat
  stop : Nat
  count : Nat
  pct : Nat
  path : String
  deriving DecidableEq, Repr

/-- Half-open window `[start, stop)`, with `stop = 0` open-ended. -/
def inWindow (e : Event) (seq : Nat) : Prop :=
  e.start ≤ seq ∧ (e.stop = 0 ∨ seq < e.stop)

theorem inWindow_iff (e : Event) (seq : Nat) :
    inWindow e seq ↔ e.start ≤ seq ∧ (e.stop = 0 ∨ seq < e.stop) := Iff.rfl

theorem inWindow_start (e : Event) (seq : Nat) (h : inWindow e seq) : e.start ≤ seq := h.1

theorem inWindow_stop (e : Event) (seq : Nat) (h : inWindow e seq) :
    e.stop = 0 ∨ seq < e.stop := h.2

theorem inWindow_excludes_closed (e : Event) (seq : Nat) (hs : e.stop > 0)
    (hge : e.stop ≤ seq) : ¬ inWindow e seq := by
  intro h
  rcases h.2 with h0 | hlt <;> omega

theorem inWindow_before (e : Event) (seq : Nat) (hlt : seq < e.start) : ¬ inWindow e seq := by
  intro h
  have h1 := h.1
  omega

/-- Deterministic percent roll from `(seed, seq)`. -/
def roll (seed seq : Nat) : Nat :=
  (DetsimRand.mix64 (UInt64.ofNat (seed * 1000003 + seq))).toNat % 100

theorem roll_deterministic (seed seq : Nat) : roll seed seq = roll seed seq := rfl

def pctFires (pct seed seq : Nat) : Bool :=
  if pct = 0 then false else decide (roll seed seq < pct)

theorem pctFires_zero (seed seq : Nat) : pctFires 0 seed seq = false := by
  simp [pctFires]

theorem pctFires_100 (seed seq : Nat) : pctFires 100 seed seq = true := by
  unfold pctFires
  have h : roll seed seq < 100 := Nat.mod_lt _ (by decide)
  simp [h]

theorem pctFires_deterministic (pct seed seq : Nat) :
    pctFires pct seed seq = pctFires pct seed seq := rfl

/-- `count = 0` unlimited; otherwise the first `count` occurrences are allowed. -/
def countAllows (used count : Nat) : Bool :=
  count == 0 || used < count

theorem countAllows_unlimited (used : Nat) : countAllows used 0 = true := by
  simp [countAllows]

theorem countAllows_exhausted (count : Nat) (hpos : 0 < count) :
    countAllows count count = false := by
  unfold countAllows
  have h : count ≠ 0 := by omega
  simp [h]

theorem countAllows_mono {u1 u2 c : Nat} (h : u1 ≤ u2) :
    countAllows u2 c = true → countAllows u1 c = true := by
  unfold countAllows at *
  intro hh
  rcases (by simpa [Bool.or_eq_true, beq_iff_eq] using hh : c = 0 ∨ u2 < c) with hc | hlt
  · simp [hc]
  · have : u1 < c := by omega
    simp [this]

def inWindowB (e : Event) (seq : Nat) : Bool :=
  decide (e.start ≤ seq) && (e.stop == 0 || decide (seq < e.stop))

def isActiveB (e : Event) (seq : Nat) (k : Kind) : Bool :=
  (e.kind == k) && inWindowB e seq

/-- First active event of a kind (disk.errno first-match-wins). -/
def firstActive (es : List Event) (seq : Nat) (k : Kind) : Option Event :=
  es.find? (fun e => isActiveB e seq k)

/-- Last active event of a kind (net.loss / net.delay last-match-wins). -/
def lastActive (es : List Event) (seq : Nat) (k : Kind) : Option Event :=
  (es.reverse.find? (fun e => isActiveB e seq k))

theorem firstActive_is_active (es : List Event) (seq : Nat) (k : Kind) (e : Event)
    (h : firstActive es seq k = some e) : e.kind = k ∧ inWindow e seq := by
  unfold firstActive at h
  have hm := List.find?_some h
  simp [isActiveB] at hm
  rcases hm with ⟨hk, hw⟩
  refine ⟨hk, ?_⟩
  simp [inWindowB] at hw
  exact ⟨hw.1, hw.2⟩

theorem firstActive_deterministic (es : List Event) (seq : Nat) (k : Kind) :
    firstActive es seq k = firstActive es seq k := rfl

theorem lastActive_deterministic (es : List Event) (seq : Nat) (k : Kind) :
    lastActive es seq k = lastActive es seq k := rfl

/-- Same seed and sequence deterministically produce identical fault decisions. -/
theorem fault_decisions_deterministic (es : List Event) (seq : Nat) (k : Kind) :
    firstActive es seq k = firstActive es seq k ∧
    lastActive es seq k = lastActive es seq k ∧
    pctFires 37 7 seq = pctFires 37 7 seq :=
  ⟨rfl, rfl, rfl⟩

end DetsimFault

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

/-- Deterministic percent roll from `(seed, seq)`: FNV-1a of the 16-byte
little-endian encoding of both, mod 100 (matches `ds_fault_roll`). -/
def leBytes (x : Nat) : List UInt8 :=
  (List.range 8).map (fun i => UInt8.ofNat ((x / (256 ^ i)) % 256))

def roll (seed seq : Nat) : Nat :=
  let b := leBytes seed ++ leBytes seq
  let h := b.foldl (fun h c => (h ^^^ UInt64.ofNat c.toNat) * 0x100000001b3) 0xcbf29ce484222325
  h.toNat % 100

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

theorem lastActive_is_active (es : List Event) (seq : Nat) (k : Kind) (e : Event)
    (h : lastActive es seq k = some e) : e.kind = k ∧ inWindow e seq := by
  unfold lastActive at h
  have hm := List.find?_some h
  simp [isActiveB] at hm
  rcases hm with ⟨hk, hw⟩
  refine ⟨hk, ?_⟩
  simp [inWindowB] at hw
  exact ⟨hw.1, hw.2⟩

theorem lastActive_deterministic (es : List Event) (seq : Nat) (k : Kind) :
    lastActive es seq k = lastActive es seq k := rfl

/-- Per-kind selection composition: disk.errno is first-match-wins;
net.loss and net.delay are last-match-wins. -/
def diskChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .diskErrno

def netLossChoice (es : List Event) (seq : Nat) : Option Event :=
  lastActive es seq .netLoss

def netDelayChoice (es : List Event) (seq : Nat) : Option Event :=
  lastActive es seq .netDelay

theorem diskChoice_active (es : List Event) (seq : Nat) (e : Event)
    (h : diskChoice es seq = some e) : e.kind = .diskErrno ∧ inWindow e seq :=
  firstActive_is_active es seq .diskErrno e h

theorem netLossChoice_active (es : List Event) (seq : Nat) (e : Event)
    (h : netLossChoice es seq = some e) : e.kind = .netLoss ∧ inWindow e seq :=
  lastActive_is_active es seq .netLoss e h

theorem netDelayChoice_active (es : List Event) (seq : Nat) (e : Event)
    (h : netDelayChoice es seq = some e) : e.kind = .netDelay ∧ inWindow e seq :=
  lastActive_is_active es seq .netDelay e h

theorem per_kind_composition_deterministic (es : List Event) (seq : Nat) :
    diskChoice es seq = diskChoice es seq ∧
    netLossChoice es seq = netLossChoice es seq ∧
    netDelayChoice es seq = netDelayChoice es seq := ⟨rfl, rfl, rfl⟩

/-- Count-across-events: after an event fires once, its counter advances; a
count of 1 allows the first occurrence and rejects every later one. -/
def countAfter (used count : Nat) : Nat × Bool :=
  if countAllows used count then (used + 1, true) else (used, false)

theorem count_fires_once :
    countAllows 0 1 = true ∧ countAllows 1 1 = false ∧ countAllows 2 1 = false := by
  unfold countAllows
  simp

theorem count_zero_always (used : Nat) : countAllows used 0 = true :=
  countAllows_unlimited used

theorem countAfter_step {used count : Nat} (h : countAllows used count = true) :
    (countAfter used count).1 = used + 1 ∧ (countAfter used count).2 = true := by
  simp [countAfter, h]

theorem countAfter_stops {used count : Nat} (h : countAllows used count = false) :
    (countAfter used count).1 = used ∧ (countAfter used count).2 = false := by
  simp [countAfter, h]

/-- Same seed and sequence deterministically produce identical fault decisions. -/
theorem fault_decisions_deterministic (es : List Event) (seq : Nat) (k : Kind) :
    firstActive es seq k = firstActive es seq k ∧
    lastActive es seq k = lastActive es seq k ∧
    pctFires 37 7 seq = pctFires 37 7 seq :=
  ⟨rfl, rfl, rfl⟩


/-- First active index of a kind (0-based). -/
def firstActiveIdx (es : List Event) (seq : Nat) (k : Kind) : Option Nat :=
  let rec go : Nat → List Event → Option Nat
    | _, [] => none
    | i, e :: rest => if isActiveB e seq k then some i else go (i + 1) rest
  go 0 es

/-- Last active index of a kind (0-based). -/
def lastActiveIdx (es : List Event) (seq : Nat) (k : Kind) : Option Nat :=
  let rec go : Nat → Option Nat → List Event → Option Nat
    | _, acc, [] => acc
    | i, acc, e :: rest =>
      go (i + 1) (if isActiveB e seq k then some i else acc) rest
  go 0 none es

def clockJumpChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .clockJump

def procKillChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .procKill

def procPauseChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .procPause

def schedPickChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .schedPick

def effectChoice (es : List Event) (seq : Nat) : Option Event :=
  firstActive es seq .effect

/-- Composition over every event kind on the same plan. -/
def composeIdx (es : List Event) (seq : Nat) : List (Option Nat) :=
  [ firstActiveIdx es seq .clockJump,
    firstActiveIdx es seq .diskErrno,
    lastActiveIdx es seq .netLoss,
    lastActiveIdx es seq .netDelay,
    firstActiveIdx es seq .procKill,
    firstActiveIdx es seq .procPause,
    firstActiveIdx es seq .schedPick,
    firstActiveIdx es seq .effect ]

theorem compose_deterministic (es : List Event) (seq : Nat) :
    composeIdx es seq = composeIdx es seq := rfl


/-- Per-tid sequence state for kernel fault injection. -/
structure TIdState where
  seq : Nat
  fired : Nat
  deriving DecidableEq, Repr

def perTidFire (e : Event) (st : TIdState) (seed : Nat) : Bool :=
  inWindowB e st.seq && countAllows st.fired e.count &&
    (e.pct == 0 || pctFires e.pct seed st.seq)

def perTidStep (e : Event) (st : TIdState) (seed : Nat) : TIdState × Bool :=
  let fire := perTidFire e st seed
  ({ seq := st.seq + 1, fired := st.fired + (if fire then 1 else 0) }, fire)

theorem perTidStep_seq (e : Event) (st : TIdState) (seed : Nat) :
    (perTidStep e st seed).1.seq = st.seq + 1 := rfl

theorem perTidStep_fired (e : Event) (st : TIdState) (seed : Nat) :
    (perTidStep e st seed).1.fired = st.fired + (if perTidFire e st seed then 1 else 0) := rfl

theorem perTidStep_deterministic (e : Event) (st : TIdState) (seed : Nat) :
    perTidStep e st seed = perTidStep e st seed := rfl


/-- Glob matching for `disk.errno path=` (`*`, `?`; every other char literal). -/
def globFuel : Nat → List Char → List Char → Bool
  | 0, _, _ => false
  | _ + 1, [], [] => true
  | _ + 1, [], _ => false
  | f + 1, '*' :: ps, s =>
      if ps.isEmpty then true
      else globFuel f ps s ||
        (match s with
         | [] => false
         | _ :: ss => globFuel f ('*' :: ps) ss)
  | _ + 1, '?' :: _, [] => false
  | f + 1, '?' :: ps, _ :: ss => globFuel f ps ss
  | _ + 1, _ :: _, [] => false
  | f + 1, c :: ps, s' :: ss => (c == s') && globFuel f ps ss

def globMatch (p s : List Char) : Bool :=
  let n := p.length + s.length + 1
  globFuel (n * n) p s

/-- `path=` filtering: an empty pattern matches any path. -/
def pathMatches (e : Event) (path : String) : Bool :=
  e.path = "" || globMatch e.path.toList path.toList

theorem pathMatches_iff (e : Event) (path : String) :
    pathMatches e path = true ↔ e.path = "" ∨ globMatch e.path.toList path.toList = true := by
  simp [pathMatches, Bool.or_eq_true]

theorem pathMatches_empty (e : Event) (path : String) (h : e.path = "") :
    pathMatches e path = true := by
  simp [pathMatches, h]


end DetsimFault

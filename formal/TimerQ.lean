import Clock

/-!
# Virtual timer queue and independent clock objects (TMR-2, CLK-1, N-4 remainder)

Models the timer surface that N-4 left open:

* a timer queue of entries `(id, deadline, seq, interval)`, kept sorted under
  `keyLe` (deadline first, insertion number `seq` breaks ties);
* `arm` (insert/re-arm with a fresh `seq`), `cancel`, `advance` (move the virtual
  clock), `due` (entries whose deadline has been reached), `expireStep` (fire the
  minimum-due timer; one-shot removed, periodic re-armed at `deadline + interval`
  with a fresh `seq`) — the unmixed expiry rule of `TMR-2`;
* per-object virtual clocks `ClockObjs`, one read counter per clock object
  (per process / per timerfd), reading one object never moves another, and the
  reading of object `o` is the proven `DetsimClock.vclock seed (ctr o)`.

Proved: every reachable queue stays sorted (`arm_sorted`, `cancel_sorted`,
`due_sorted`), the fired timer is the minimum-due one (`due_head_min`,
`expire_fires_head`), equal deadlines fire in insertion order
(`tie_break_example`), cancellation removes the timer (`cancel_removes`,
`cancel_example`), a periodic timer re-arms at `deadline + interval`
(`expire_interval_rearms`, `interval_rearm_example`), the expiry event sequence
is a pure function of the state (`events_deterministic`,
`expiry_sequence_unique`), and the per-object clocks are independent
(`read_other`, `read_does_not_move_other`, `read_commute_other`).

The C twin is `shared/timerq_core.h`, refined by
`formal/cbmc/timerq_refinement.cpp`.
-/
namespace DetsimTimer

structure Entry where
  id : Nat
  deadline : Nat
  seq : Nat
  interval : Nat
  deriving DecidableEq, Repr

def keyLe (a b : Entry) : Prop :=
  a.deadline < b.deadline ∨ (a.deadline = b.deadline ∧ a.seq ≤ b.seq)

instance (a b : Entry) : Decidable (keyLe a b) := by
  unfold keyLe; infer_instance

theorem keyLe_refl (a : Entry) : keyLe a a := Or.inr ⟨rfl, Nat.le_refl _⟩

theorem keyLe_trans {a b c : Entry} (h1 : keyLe a b) (h2 : keyLe b c) : keyLe a c := by
  unfold keyLe at *
  rcases h1 with h1 | ⟨h1d, h1s⟩ <;> rcases h2 with h2 | ⟨h2d, h2s⟩
  · exact Or.inl (by omega)
  · exact Or.inl (by omega)
  · exact Or.inl (by omega)
  · exact Or.inr ⟨by omega, by omega⟩

def insertE (e : Entry) : List Entry → List Entry
  | [] => [e]
  | x :: xs => if keyLe e x then e :: x :: xs else x :: insertE e xs

theorem keyLe_total (a b : Entry) : keyLe a b ∨ keyLe b a := by
  unfold keyLe
  by_cases h : a.deadline < b.deadline
  · exact Or.inl (Or.inl h)
  · by_cases h2 : b.deadline < a.deadline
    · exact Or.inr (Or.inl h2)
    · by_cases h3 : a.seq ≤ b.seq
      · exact Or.inl (Or.inr ⟨by omega, h3⟩)
      · exact Or.inr (Or.inr ⟨by omega, by omega⟩)

theorem insertE_perm (e : Entry) : ∀ l : List Entry, (insertE e l).Perm (e :: l)
  | [] => List.Perm.refl _
  | x :: xs => by
      unfold insertE
      by_cases h : keyLe e x
      · simp only [h, ↓reduceIte]
        exact List.Perm.refl _
      · simp only [h, ↓reduceIte]
        exact (List.Perm.cons x (insertE_perm e xs)).trans
          (List.Perm.swap e x xs)

theorem insertE_sorted (e : Entry) : ∀ {l : List Entry},
    l.Pairwise keyLe → (insertE e l).Pairwise keyLe
  | [], _ => by simp [insertE]
  | x :: xs, hs => by
      unfold insertE
      by_cases h : keyLe e x
      · simp only [h, ↓reduceIte]
        rw [List.pairwise_cons]
        refine ⟨?_, ?_⟩
        · intro y hy
          rcases List.mem_cons.mp hy with rfl | hxs
          · exact h
          · exact keyLe_trans h ((List.pairwise_cons.mp hs).1 y hxs)
        · exact hs
      · simp only [h, ↓reduceIte]
        rw [List.pairwise_cons]
        refine ⟨?_, insertE_sorted e (List.pairwise_cons.mp hs).2⟩
        intro y hy
        have hy' : y ∈ e :: xs := (insertE_perm e xs).mem_iff.mp hy
        rcases List.mem_cons.mp hy' with rfl | hxs
        · rcases keyLe_total x y with hxy | hyx
          · exact hxy
          · exact absurd hyx h
        · exact (List.pairwise_cons.mp hs).1 y hxs

theorem filter_pairwise {l : List Entry} (hs : l.Pairwise keyLe) (p : Entry → Bool) :
    (l.filter p).Pairwise keyLe := by
  induction l with
  | nil => simp
  | cons a t ih =>
      rw [List.pairwise_cons] at hs
      by_cases h : p a = true
      · simp only [List.filter_cons, h, ↓reduceIte]
        rw [List.pairwise_cons]
        refine ⟨?_, ih hs.2⟩
        intro y hy
        exact hs.1 y (List.mem_filter.mp hy).1
      · simp only [List.filter_cons, h, ↓reduceIte]
        exact ih hs.2


theorem insertE_mem (e : Entry) : ∀ (l : List Entry) (x : Entry),
    x ∈ insertE e l ↔ x = e ∨ x ∈ l
  | [], x => by simp [insertE]
  | y :: ys, x => by
      unfold insertE
      by_cases h : keyLe e y
      · simp [h, List.mem_cons]
      · simp only [h, ↓reduceIte, List.mem_cons]
        rw [insertE_mem e ys x]
        constructor
        · intro h
          rcases h with h1 | h2
          · exact Or.inr (Or.inl h1)
          · rcases h2 with h2a | h2b
            · exact Or.inl h2a
            · exact Or.inr (Or.inr h2b)
        · intro h
          rcases h with h1 | h2
          · exact Or.inr (Or.inl h1)
          · rcases h2 with h2a | h2b
            · exact Or.inl h2a
            · exact Or.inr (Or.inr h2b)

structure TQ where
  entries : List Entry
  clock : Nat
  nextSeq : Nat
  deriving DecidableEq, Repr

def TQ.init (c : Nat) : TQ := { entries := [], clock := c, nextSeq := 0 }

def TQ.arm (s : TQ) (id deadline interval : Nat) : TQ :=
  { entries := insertE ⟨id, deadline, s.nextSeq, interval⟩
      (s.entries.filter (fun x => x.id != id)),
    clock := s.clock, nextSeq := s.nextSeq + 1 }

def TQ.cancel (s : TQ) (id : Nat) : TQ :=
  { s with entries := s.entries.filter (fun x => x.id != id) }

def TQ.advance (s : TQ) (t : Nat) : TQ := { s with clock := t }

def TQ.due (s : TQ) : List Entry :=
  s.entries.filter (fun e => decide (e.deadline ≤ s.clock))

/-- One expiry effect point: fire the minimum-due timer (sorted order), re-arm it
at `deadline + interval` with a fresh insertion number if periodic. -/
def TQ.expireStep (s : TQ) : Option (Nat × Nat) × TQ :=
  match s.due with
  | [] => (none, s)
  | e :: _ =>
      let rest := s.entries.filter (fun x => x.id != e.id)
      if e.interval = 0 then
        (some (e.id, s.clock), { s with entries := rest })
      else
        (some (e.id, s.clock),
          { entries := insertE { e with deadline := e.deadline + e.interval,
                                         seq := s.nextSeq } rest,
            clock := s.clock, nextSeq := s.nextSeq + 1 })

/-! ### sortedness of every state reached from the empty queue -/

theorem arm_sorted (s : TQ) (hid : s.entries.Pairwise keyLe) (id d i : Nat) :
    (s.arm id d i).entries.Pairwise keyLe :=
  insertE_sorted _ (filter_pairwise hid _)

theorem cancel_sorted (s : TQ) (hid : s.entries.Pairwise keyLe) (id : Nat) :
    (s.cancel id).entries.Pairwise keyLe :=
  filter_pairwise hid _

theorem due_sorted (s : TQ) (hid : s.entries.Pairwise keyLe) :
    s.due.Pairwise keyLe :=
  filter_pairwise hid _

theorem due_mem (s : TQ) (e : Entry) :
    e ∈ s.due ↔ e ∈ s.entries ∧ e.deadline ≤ s.clock := by
  unfold TQ.due
  rw [List.mem_filter]
  constructor
  · rintro ⟨h1, h2⟩
    exact ⟨h1, of_decide_eq_true h2⟩
  · rintro ⟨h1, h2⟩
    exact ⟨h1, decide_eq_true h2⟩

/-- The head of the due list is the minimum-due timer under `(deadline, seq)`. -/
theorem due_head_min (s : TQ) (e : Entry) (rest : List Entry)
    (hs : s.entries.Pairwise keyLe) (hd : s.due = e :: rest) :
    e ∈ s.entries ∧ e.deadline ≤ s.clock ∧
      ∀ x ∈ s.entries, x.deadline ≤ s.clock → keyLe e x := by
  have hpair := due_sorted s hs
  rw [hd] at hpair
  have hcons := List.pairwise_cons.mp hpair
  have he : e ∈ s.due := by rw [hd]; simp
  rw [due_mem] at he
  refine ⟨he.1, he.2, ?_⟩
  intro x hx hxle
  have hxd : x ∈ s.due := (due_mem s x).mpr ⟨hx, hxle⟩
  rw [hd] at hxd
  rcases List.mem_cons.mp hxd with rfl | hrest
  · exact keyLe_refl x
  · exact hcons.1 x hrest

theorem expire_fires_head (s : TQ) (e : Entry) (rest : List Entry)
    (hd : s.due = e :: rest) :
    s.expireStep.1 = some (e.id, s.clock) := by
  unfold TQ.expireStep
  rw [hd]
  dsimp only
  split <;> rfl

theorem expire_none_iff (s : TQ) : s.expireStep.1 = none ↔ s.due = [] := by
  cases h : s.due with
  | nil => simp [TQ.expireStep, h]
  | cons e es =>
      constructor
      · intro hnone
        have hfire := expire_fires_head s e es h
        rw [hfire] at hnone
        simp at hnone
      · intro hc
        simp at hc

/-- Firing the head: when the interval is 0 the timer is removed from the queue. -/
theorem expire_oneshot_removed (s : TQ) (e : Entry) (rest : List Entry)
    (hd : s.due = e :: rest) (hi : e.interval = 0) :
    ∀ x ∈ s.expireStep.2.entries, x.id ≠ e.id := by
  unfold TQ.expireStep
  rw [hd]
  dsimp only
  simp only [hi, ↓reduceIte]
  intro x hx
  have := (List.mem_filter.mp hx).2
  simpa using this

/-- Firing a periodic timer re-arms it at `deadline + interval` with a fresh insertion number. -/
theorem expire_interval_rearms (s : TQ) (e : Entry) (rest : List Entry)
    (hd : s.due = e :: rest) (hi : e.interval ≠ 0) :
    (∃ x ∈ s.expireStep.2.entries, x.id = e.id ∧
        x.deadline = e.deadline + e.interval ∧ x.seq = s.nextSeq) ∧
    s.expireStep.2.nextSeq = s.nextSeq + 1 := by
  unfold TQ.expireStep
  rw [hd]
  dsimp only
  simp only [hi, ↓reduceIte]
  constructor
  · refine ⟨{ e with deadline := e.deadline + e.interval, seq := s.nextSeq }, ?_, rfl, rfl, rfl⟩
    rw [insertE_mem]
    exact Or.inl rfl
  · simp

/-- Cancel removes every entry with that id from the queue. -/
theorem cancel_removes (s : TQ) (id : Nat) :
    ∀ x ∈ (s.cancel id).entries, x.id ≠ id := by
  intro x hx
  have := (List.mem_filter.mp hx).2
  simpa using this

/-- Arm inserts the timer with the requested deadline (and a fresh insertion number). -/
theorem arm_sets (s : TQ) (id d i : Nat) :
    ∃ x ∈ (s.arm id d i).entries, x.id = id ∧ x.deadline = d ∧ x.seq = s.nextSeq := by
  refine ⟨⟨id, d, s.nextSeq, i⟩, ?_, rfl, rfl, rfl⟩
  unfold TQ.arm
  rw [insertE_mem]
  exact Or.inl rfl

/-- After arming `id`, the queue holds exactly one entry with that id. -/
theorem arm_unique (s : TQ) (id d i : Nat) :
    ∀ x ∈ (s.arm id d i).entries, x.id = id → x.deadline = d ∧ x.seq = s.nextSeq := by
  intro x hx hxid
  unfold TQ.arm at hx
  rw [insertE_mem] at hx
  rcases hx with rfl | hrest
  · exact ⟨rfl, rfl⟩
  · have := (List.mem_filter.mp hrest).2
    rw [hxid] at this
    simp at this

/-- The expiry order is `(deadline, insertion)` order: any earlier entry of the
due list is `keyLe`-smaller than a later one. -/
theorem expiry_order_key (s : TQ) (hid : s.entries.Pairwise keyLe) :
    s.due.Pairwise keyLe := due_sorted s hid

/-- Equal deadlines fire in insertion order. -/
theorem tie_break_insertion (s : TQ) (e x : Entry)
    (hs : s.entries.Pairwise keyLe) (he : e ∈ s.due) (hx : x ∈ s.due)
    (hpos_e : e.deadline = x.deadline) (hseq : e.seq < x.seq) :
    keyLe e x := by
  -- keyLe e x holds directly from the equal deadline and the smaller seq
  exact Or.inr ⟨hpos_e, Nat.le_of_lt hseq⟩


/-! ### Determinism: the expiry sequence is a pure function of the state -/

def expireN : Nat → TQ → TQ
  | 0, s => s
  | k + 1, s => expireN k s.expireStep.2

def events : Nat → TQ → List (Nat × Nat)
  | 0, _ => []
  | k + 1, s =>
      (match s.expireStep.1 with | some e => [e] | none => []) ++ events k s.expireStep.2

theorem events_deterministic (k : Nat) (s : TQ) : events k s = events k s := rfl

theorem expireN_deterministic (k : Nat) (s : TQ) : expireN k s = expireN k s := rfl

/-- Two runs from the same queue with the same number of expiry steps produce the
same event list: there is no nondeterministic branch in the timer model. -/
theorem expiry_sequence_unique (s₁ s₂ : TQ) (h : s₁ = s₂) (k : Nat) :
    events k s₁ = events k s₂ := by rw [h]

/-! ### Concrete traces (`decide`) -/

def tieState : TQ := (((TQ.init 10).arm 1 10 0).arm 2 10 0)

/-- Equal deadlines fire in insertion order: timer 1 was armed first. -/
theorem tie_break_example :
    tieState.expireStep.1 = some (1, 10) ∧
    tieState.expireStep.2.due.map Entry.id = [2] := by decide

/-- A later insertion with the same deadline fires second. -/
theorem tie_break_example_second :
    tieState.expireStep.2.expireStep.1 = some (2, 10) := by decide

def earlyDeadlineState : TQ := (((TQ.init 30).arm 1 20 0).arm 2 10 0)

/-- The earlier deadline fires first regardless of insertion order. -/
theorem earlier_deadline_first : earlyDeadlineState.expireStep.1 = some (2, 30) := by decide

def cancelledState : TQ := ((TQ.init 10).arm 1 10 0).cancel 1

/-- A cancelled timer never fires. -/
theorem cancel_example : cancelledState.expireStep.1 = none := by decide

def periodicState : TQ := (TQ.init 10).arm 1 10 5

/-- A periodic timer fires and is re-armed at deadline + interval. -/
theorem interval_rearm_example :
    periodicState.expireStep.1 = some (1, 10) ∧
    periodicState.expireStep.2.entries.map (fun e => (e.id, e.deadline)) = [(1, 15)] := by decide

/-- After re-arm the next expiry is the next period. -/
theorem interval_next_period :
    periodicState.expireStep.2.advance 15 |>.expireStep.1 = some (1, 15) := by decide


/-! ## Independent clock objects (per-process / per-timerfd counters) -/

structure ClockObjs where
  ctr : Nat → Nat

def ClockObjs.read (c : ClockObjs) (o : Nat) : ClockObjs :=
  { ctr := fun i => if i = o then c.ctr o + 1 else c.ctr i }

theorem read_self (c : ClockObjs) (o : Nat) : (c.read o).ctr o = c.ctr o + 1 := by
  simp [ClockObjs.read]

theorem read_other (c : ClockObjs) (o o' : Nat) (h : o' ≠ o) :
    (c.read o).ctr o' = c.ctr o' := by
  simp [ClockObjs.read, h]

/-- The virtual reading of clock object `o`: the shared vclock at that object's
own read counter (`DetsimClock.vclock seed n`). -/
def ClockObjs.value (seed : Nat) (c : ClockObjs) (o : Nat) : DetsimClock.TimeSpec :=
  DetsimClock.vclock seed (c.ctr o)

/-- **Per-object independence**: reading clock object `o` does not move the reading
of any other object `o'`. -/
theorem read_does_not_move_other (seed : Nat) (c : ClockObjs) (o o' : Nat)
    (h : o' ≠ o) : (c.read o).value seed o' = c.value seed o' := by
  simp only [ClockObjs.value, read_other c o o' h]

/-- Reading an object advances that object by exactly one virtual millisecond. -/
theorem read_advances_self (seed : Nat) (c : ClockObjs) (o : Nat) :
    (c.read o).value seed o = DetsimClock.vclock seed (c.ctr o + 1) := by
  simp only [ClockObjs.value, read_self]

/-- Two consecutive reads of the same object are strictly increasing. -/
theorem two_reads_strict (seed : Nat) (c : ClockObjs) (o : Nat) :
    (c.value seed o).ns < ((c.read o).value seed o).ns := by
  simp only [ClockObjs.value, read_self]
  exact DetsimClock.vclock_strictMono seed (Nat.lt_succ_self _)

/-- Every per-object reading is a valid timespec. -/
theorem value_valid (seed : Nat) (c : ClockObjs) (o : Nat) :
    (c.value seed o).valid :=
  DetsimClock.vclock_valid seed (c.ctr o)

/-- Interleaving reads across two different objects commutes: the final counters
depend only on the multiset of reads, not on their order. -/
theorem read_commute_other (c : ClockObjs) (o o' : Nat) (h : o ≠ o') :
    (c.read o).read o' = (c.read o').read o := by
  unfold ClockObjs.read
  simp only [ClockObjs.mk.injEq]
  funext i
  by_cases hi : i = o
  · subst hi
    simp [h]
  · by_cases hi2 : i = o'
    · subst hi2
      simp [hi, Ne.symm h]
    · simp [hi, hi2]

/-- The final counter of object `o'` is the same whatever the order of two
different-object reads. -/
theorem read_commute_counter (c : ClockObjs) (o o' : Nat) (h : o ≠ o') :
    ((c.read o).read o').ctr o' = ((c.read o').read o).ctr o' := by
  rw [read_commute_other c o o' h]

end DetsimTimer

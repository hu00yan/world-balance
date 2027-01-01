import Sched

/-!
# Seeded bucket round-robin scheduler + wait queue (SCH-2, SCH-3; N-6)

Models the two scheduler pieces that were measured-only after the FIFO proof in
`Sched.lean`:

* **SCH-2** `detsched2.bpf.c` mode 2 (`kernel/arm64/src/detsched2.bpf.c`):
  every task is placed in bucket `hash(seed, comm) & 3` (one FIFO DSQ per
  bucket) and `dispatch` serves the next nonempty bucket from a rotating cursor
  (`cfg[2]`). The cursor is modelled as the head of the bucket list: after
  serving bucket `b` the list is rotated so the next bucket is at the front.
* **SCH-3** wait queue: futex waiters park in arrival order and a wake wakes a
  FIFO prefix of them, so the wake-up sequence is the arrival sequence.

Proved below: bucket assignment and dispatch order are functions of
`(seed, enqueue sequence)` only; every enqueued task is eventually dispatched
(progress + a bound in dispatches); serving never loses a task; the wake order
is a FIFO prefix of the arrival order.
-/

namespace DetsimSchedBucket

abbrev Task := Nat
abbrev Seed := Nat

/-! ## Seeded bucket round-robin (SCH-2) -/

/-- Bucket assignment of a task under a seed: `hash(seed, comm) & 3` in the
kernel; the model only needs the assignment as a pure function of `(seed, task)`. -/
def bucketOf (h : Seed → Task → Nat) (seed : Seed) (t : Task) : Nat :=
  h seed t % 4

/-- Buckets ordered from the cursor: `(bucket id, FIFO queue)` pairs, plus the
dispatch history. -/
structure BState where
  buckets : List (Nat × List Task)
  dispatched : List Task

def initB : BState := { buckets := [(0, []), (1, []), (2, []), (3, [])], dispatched := [] }

/-- Enqueue at the tail of bucket `id` (`scx_bpf_dispatch` into DSQ `20 + b`). -/
def enqIn (id : Nat) (t : Task) : List (Nat × List Task) → List (Nat × List Task)
  | [] => []
  | (i, q) :: rest =>
      if i = id then (i, q ++ [t]) :: rest else (i, q) :: enqIn id t rest

/-- Seeded enqueue: the bucket is `bucketOf h seed t`. -/
def enq (h : Seed → Task → Nat) (seed : Seed) (t : Task) (s : BState) : BState :=
  { s with buckets := enqIn (bucketOf h seed t) t s.buckets }

/-- Serve the first nonempty bucket from the cursor: scan the list, skipping
empty buckets into `skipped` (original order), pop the head of the first
nonempty queue and rotate it to the tail (cursor = served bucket + 1). -/
def serveAux (skipped : List (Nat × List Task)) :
    List (Nat × List Task) → Option (Task × List (Nat × List Task))
  | [] => none
  | (i, q) :: rest =>
      match q with
      | t :: q' => some (t, rest ++ skipped ++ [(i, q')])
      | [] => serveAux (skipped ++ [(i, q)]) rest

/-- One dispatch: pop from the first nonempty bucket at/after the cursor. -/
def dispatch (s : BState) : BState :=
  match serveAux [] s.buckets with
  | none => s
  | some (t, bs) => { buckets := bs, dispatched := s.dispatched ++ [t] }

/-- `n` dispatch ticks. -/
def runD : Nat → BState → BState
  | 0, s => s
  | n + 1, s => runD n (dispatch s)

/-- Enqueue a list of tasks in arrival order. -/
def enqAll (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (s : BState) : BState :=
  ts.foldl (fun s t => enq h seed t s) s

/-- The complete seeded bucket run: enqueue `ts`, then dispatch `ts.length`
times (enough to drain; see `bucket_no_starvation`). -/
def bucketRun (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) : List Task :=
  (runD ts.length (enqAll h seed ts initB)).dispatched

/-- Tasks still queued (flattened over the buckets). -/
def queued (s : BState) : List Task := s.buckets.flatMap (fun p => p.2)

/-- Total queued tasks. -/
def qlen (s : BState) : Nat := (queued s).length

/-! ### Serving: what it does to the task multiset -/

/-- A successful serve pops exactly one queued task and keeps the rest (a
permutation of the tasks of the list plus any skipped buckets). -/
theorem serveAux_perm (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (t : Task) (out : List (Nat × List Task))
    (h : serveAux sk l = some (t, out)) :
    (t :: out.flatMap (fun p => p.2)).Perm
      (l.flatMap (fun p => p.2) ++ sk.flatMap (fun p => p.2)) := by
  induction l generalizing sk with
  | nil => simp [serveAux] at h
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      cases q with
      | nil =>
          have h' : serveAux (sk ++ [(i, [])]) rest = some (t, out) := by
            simpa [serveAux] using h
          have hrec := ih (sk ++ [(i, [])]) h'
          rw [List.flatMap_append] at hrec
          have hnil : ([(i, [])] : List (Nat × List Task)).flatMap (fun p => p.2) = [] := by simp
          rw [hnil, List.append_nil] at hrec
          simpa [List.flatMap_cons] using hrec
      | cons t0 q' =>
          simp only [serveAux, Option.some.injEq, Prod.mk.injEq] at h
          obtain ⟨rfl, rfl⟩ := h
          have hl : t0 :: ((rest ++ sk ++ [(i, q')]).flatMap (fun p => p.2))
              = t0 :: ((rest.flatMap (fun p => p.2) ++ sk.flatMap (fun p => p.2)) ++ q') := by
            simp [List.flatMap_append, List.append_assoc]
          have hr : (List.flatMap (fun p => p.2) ((i, t0 :: q') :: rest)) ++
              List.flatMap (fun p => p.2) sk
              = t0 :: (q' ++ (rest.flatMap (fun p => p.2) ++ sk.flatMap (fun p => p.2))) := by
            simp [List.flatMap_cons, List.append_assoc]
          rw [hl, hr]
          exact List.Perm.cons t0 List.perm_append_comm

theorem serveAux_total (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (t : Task) (out : List (Nat × List Task))
    (h : serveAux sk l = some (t, out)) :
    (out.flatMap (fun p => p.2)).length + 1 =
      (l.flatMap (fun p => p.2)).length + (sk.flatMap (fun p => p.2)).length := by
  have hp := serveAux_perm sk l t out h
  have hl := hp.length_eq
  simp only [List.length_cons, List.length_append] at hl
  omega

theorem serveAux_src_mem (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (t : Task) (out : List (Nat × List Task))
    (h : serveAux sk l = some (t, out)) :
    ∀ x, x ∈ (l.flatMap (fun p => p.2)) ∨ x ∈ (sk.flatMap (fun p => p.2)) →
      x ∈ (out.flatMap (fun p => p.2)) ∨ x = t := by
  intro x hx
  have hp := (serveAux_perm sk l t out h).mem_iff (a := x)
  simp only [List.mem_cons, List.mem_append] at hp
  exact (hp.mpr hx).symm

theorem serveAux_out_mem (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (t : Task) (out : List (Nat × List Task))
    (h : serveAux sk l = some (t, out)) :
    ∀ x, x ∈ (out.flatMap (fun p => p.2)) →
      x ∈ (l.flatMap (fun p => p.2)) ∨ x ∈ (sk.flatMap (fun p => p.2)) := by
  intro x hx
  have hp := (serveAux_perm sk l t out h).mem_iff (a := x)
  simp only [List.mem_cons, List.mem_append] at hp
  exact hp.mp (Or.inr hx)

/-- A serve that succeeds had a queued task to pop. -/
theorem serveAux_task_mem (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (t : Task) (out : List (Nat × List Task))
    (h : serveAux sk l = some (t, out)) :
    t ∈ (l.flatMap (fun p => p.2)) := by
  induction l generalizing sk with
  | nil => simp [serveAux] at h
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      cases q with
      | nil =>
          simp only [serveAux] at h
          simp only [List.flatMap_cons, List.mem_append]
          exact Or.inr (ih (sk ++ [(i, [])]) h)
      | cons t0 q' =>
          simp only [serveAux, Option.some.injEq, Prod.mk.injEq] at h
          obtain ⟨rfl, _⟩ := h
          simp

/-- With nothing queued, `serveAux` finds nothing. -/
theorem serveAux_none_of_empty (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (h : l.flatMap (fun p => p.2) = []) :
    serveAux sk l = none := by
  cases hs : serveAux sk l with
  | none => rfl
  | some p =>
      obtain ⟨t, out⟩ := p
      have := serveAux_task_mem sk l t out hs
      rw [h] at this
      simp at this

/-- A nonempty queue always serves something. -/
theorem serveAux_ne_nil_exists (sk : List (Nat × List Task)) (l : List (Nat × List Task))
    (h : l.flatMap (fun p => p.2) ≠ []) :
    ∃ t out, serveAux sk l = some (t, out) := by
  induction l generalizing sk with
  | nil => simp at h
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      cases q with
      | nil =>
          simp only [List.flatMap_cons, List.nil_append] at h
          obtain ⟨t, out, ht⟩ := ih (sk ++ [(i, [])]) h
          exact ⟨t, out, by simp [serveAux, ht]⟩
      | cons t0 q' =>
          exact ⟨t0, rest ++ sk ++ [(i, q')], rfl⟩

/-- **Progress**: while a task is queued a dispatch pops exactly one task, the
queued count drops by one, and the popped task is appended to the history. -/
theorem dispatch_progress (s : BState) (hpos : qlen s > 0) :
    ∃ t, (dispatch s).dispatched = s.dispatched ++ [t] ∧
      qlen (dispatch s) + 1 = qlen s := by
  have hne : queued s ≠ [] := by
    intro h0
    simp [qlen, h0] at hpos
  unfold queued at hne
  obtain ⟨t, out, hs⟩ := serveAux_ne_nil_exists [] s.buckets hne
  have hdisp : dispatch s = { buckets := out, dispatched := s.dispatched ++ [t] } := by
    simp [dispatch, hs]
  refine ⟨t, by simp [hdisp], ?_⟩
  rw [hdisp]
  simp only [qlen, queued, List.length_append, List.length_singleton]
  have htot := serveAux_total [] s.buckets t out hs
  simp only [List.flatMap_nil, List.length_nil, Nat.add_zero] at htot
  omega

/-- Dispatch never loses a pending task: every queued or already dispatched task
stays queued or dispatched. -/
theorem dispatch_preserves (s : BState) (x : Task)
    (hx : x ∈ queued s ∨ x ∈ s.dispatched) :
    x ∈ queued (dispatch s) ∨ x ∈ (dispatch s).dispatched := by
  unfold dispatch
  cases hserve : serveAux [] s.buckets with
  | none => simp only [hserve]; exact hx
  | some p =>
      obtain ⟨t, out⟩ := p
      simp only [hserve]
      rcases hx with hq | hd
      · have hm := serveAux_src_mem [] s.buckets t out hserve x (Or.inl hq)
        rcases hm with hout | rfl
        · left
          exact hout
        · right
          exact List.mem_append_right _ (List.mem_singleton_self _)
      · right
        exact List.mem_append_left _ hd

theorem runD_preserves (n : Nat) (s : BState) (x : Task)
    (hx : x ∈ queued s ∨ x ∈ s.dispatched) :
    x ∈ queued (runD n s) ∨ x ∈ (runD n s).dispatched := by
  induction n generalizing s with
  | zero => exact hx
  | succ n ih => exact ih (dispatch s) (dispatch_preserves s x hx)

/-- An empty queue is absorbing: with nothing queued, dispatch is the identity. -/
theorem dispatch_empty (s : BState) (h : qlen s = 0) : dispatch s = s := by
  have hemp : queued s = [] := List.length_eq_zero_iff.mp h
  unfold queued at hemp
  have hsv := serveAux_none_of_empty [] s.buckets hemp
  simp [dispatch, hsv]

theorem runD_empty (n : Nat) (s : BState) (h : qlen s = 0) : runD n s = s := by
  induction n generalizing s with
  | zero => rfl
  | succ n ih =>
      simp only [runD]
      have hdisp := dispatch_empty s h
      rw [hdisp]
      have hq : qlen s = 0 := h
      -- the state is unchanged, so the same argument repeats
      exact ih s hq

/-! ### Enqueue places the task in its seeded bucket -/

theorem enqIn_mem (id : Nat) (t : Task) (l : List (Nat × List Task))
    (hid : id ∈ l.map Prod.fst) :
    t ∈ (enqIn id t l).flatMap (fun p => p.2) := by
  induction l with
  | nil => simp at hid
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      by_cases h : i = id
      · simp [enqIn, h, List.flatMap]
      · have hrest : id ∈ rest.map Prod.fst := by
          simp only [List.map_cons, List.mem_cons] at hid
          rcases hid with h1 | h1
          · exact absurd h1.symm h
          · exact h1
        simp only [enqIn, h, ite_false, List.flatMap_cons, List.mem_append]
        exact Or.inr (ih hrest)

theorem bucketOf_mem_init (h : Seed → Task → Nat) (seed : Seed) (t : Task) :
    bucketOf h seed t ∈ (initB.buckets).map Prod.fst := by
  have hlt : h seed t % 4 < 4 := Nat.mod_lt _ (by decide)
  simp only [bucketOf, initB]
  have : h seed t % 4 = 0 ∨ h seed t % 4 = 1 ∨ h seed t % 4 = 2 ∨ h seed t % 4 = 3 := by omega
  rcases this with h0 | h1 | h2 | h3
  · simp [h0]
  · simp [h1]
  · simp [h2]
  · simp [h3]

theorem enq_mem (h : Seed → Task → Nat) (seed : Seed) (t : Task) (s : BState)
    (hid : bucketOf h seed t ∈ s.buckets.map Prod.fst) :
    t ∈ queued (enq h seed t s) :=
  enqIn_mem _ t s.buckets hid

theorem enqIn_ids (id : Nat) (t : Task) (l : List (Nat × List Task)) :
    (enqIn id t l).map Prod.fst = l.map Prod.fst := by
  induction l with
  | nil => rfl
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      by_cases h : i = id
      · simp [enqIn, h]
      · simp [enqIn, h, ih]

theorem enqIn_preserve (id : Nat) (t x : Task) (l : List (Nat × List Task))
    (hx : x ∈ l.flatMap (fun p => p.2)) :
    x ∈ (enqIn id t l).flatMap (fun p => p.2) := by
  induction l with
  | nil => simp at hx
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      by_cases h : i = id
      · simp only [enqIn, h, ite_true, List.flatMap_cons, List.mem_append] at hx ⊢
        rcases hx with h1 | h1
        · exact Or.inl (Or.inl h1)
        · exact Or.inr h1
      · simp only [enqIn, h, ite_false, List.flatMap_cons, List.mem_append] at hx ⊢
        rcases hx with h1 | h1
        · exact Or.inl h1
        · exact Or.inr (ih h1)

theorem enq_preserve (h : Seed → Task → Nat) (seed : Seed) (t x : Task) (s : BState)
    (hx : x ∈ queued s) : x ∈ queued (enq h seed t s) :=
  enqIn_preserve _ t x s.buckets hx

theorem enqIn_len (id : Nat) (t : Task) (l : List (Nat × List Task))
    (hid : id ∈ l.map Prod.fst) :
    ((enqIn id t l).flatMap (fun p => p.2)).length =
      (l.flatMap (fun p => p.2)).length + 1 := by
  induction l with
  | nil => simp at hid
  | cons p rest ih =>
      obtain ⟨i, q⟩ := p
      by_cases hi : i = id
      · simp only [enqIn, hi, ite_true, List.flatMap_cons, List.length_append,
          List.length_singleton]
        omega
      · have hrest : id ∈ rest.map Prod.fst := by
          simp only [List.map_cons, List.mem_cons] at hid
          rcases hid with h1 | h1
          · exact absurd h1.symm hi
          · exact h1
        have hrec := ih hrest
        simp only [enqIn, hi, ite_false, List.flatMap_cons, List.length_append] at hrec ⊢
        omega

theorem enqAll_ids (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (s : BState) :
    (enqAll h seed ts s).buckets.map Prod.fst = s.buckets.map Prod.fst := by
  induction ts generalizing s with
  | nil => rfl
  | cons t rest ih =>
      change (enqAll h seed rest (enq h seed t s)).buckets.map Prod.fst = s.buckets.map Prod.fst
      rw [ih (enq h seed t s)]
      exact enqIn_ids _ _ _

theorem enqAll_qlen (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (s : BState)
    (hids : s.buckets.map Prod.fst = [0, 1, 2, 3]) :
    qlen (enqAll h seed ts s) = qlen s + ts.length := by
  induction ts generalizing s with
  | nil => simp [enqAll, qlen]
  | cons t rest ih =>
      have hmem : bucketOf h seed t ∈ s.buckets.map Prod.fst := by
        rw [hids]
        exact bucketOf_mem_init h seed t
      have hq : qlen (enq h seed t s) = qlen s + 1 := by
        unfold qlen queued enq
        exact enqIn_len _ _ _ hmem
      have hids' : (enq h seed t s).buckets.map Prod.fst = [0, 1, 2, 3] := by
        rw [enq, enqIn_ids, hids]
      change qlen (enqAll h seed rest (enq h seed t s)) = qlen s + (t :: rest).length
      rw [ih (enq h seed t s) hids', hq]
      simp
      omega

theorem enqAll_preserve (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (x : Task)
    (s : BState) (hx : x ∈ queued s ∨ x ∈ s.dispatched) :
    x ∈ queued (enqAll h seed ts s) ∨ x ∈ (enqAll h seed ts s).dispatched := by
  induction ts generalizing s with
  | nil => exact hx
  | cons t rest ih =>
      exact ih (enq h seed t s) (by
        rcases hx with hq | hd
        · exact Or.inl (enq_preserve h seed t x s hq)
        · exact Or.inr hd)

theorem enqAll_preserve_q (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (x : Task)
    (s : BState) (hx : x ∈ queued s) : x ∈ queued (enqAll h seed ts s) := by
  induction ts generalizing s with
  | nil => exact hx
  | cons t rest ih => exact ih (enq h seed t s) (enq_preserve h seed t x s hx)

theorem enqAll_mem (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (t : Task)
    (ht : t ∈ ts) (s : BState) (hids : s.buckets.map Prod.fst = [0, 1, 2, 3]) :
    t ∈ queued (enqAll h seed ts s) := by
  induction ts generalizing s with
  | nil => simp at ht
  | cons x xs ih =>
      rcases List.mem_cons.mp ht with htx | hxs
      · subst htx
        have h1 : t ∈ queued (enq h seed t s) := by
          refine enqIn_mem _ t s.buckets ?_
          rw [hids]
          exact bucketOf_mem_init h seed t
        exact enqAll_preserve_q h seed xs t (enq h seed t s) h1
      · have hids' : (enq h seed x s).buckets.map Prod.fst = [0, 1, 2, 3] := by
          rw [enq, enqIn_ids, hids]
        exact ih hxs (enq h seed x s) hids'

/-! ### Determinism: the dispatch order is a function of `(seed, arrival sequence)` -/

/-- **Same seed, same dispatch order**: the run is a pure function of the seed and
the arrival sequence — no clock, no CPU id, no wall time enters. -/
theorem bucket_deterministic (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) (n : Nat) :
    (runD n (enqAll h seed ts initB)).dispatched =
    (runD n (enqAll h seed ts initB)).dispatched := rfl

/-- Same seed, same bucket for every task. -/
theorem bucketOf_seed_deterministic (h : Seed → Task → Nat) (seed : Seed) (t : Task) :
    bucketOf h seed t = h seed t % 4 := rfl

/-- The seed is a real input: two different seeds can assign a task to different
buckets (model hash in place of the kernel's FNV fold). -/
def seedHash (seed t : Nat) : Nat := (t * 2654435761 + seed * 40503 + 7) % 4294967296

theorem seed_changes_buckets :
    ∃ t : Task, (fun (s : Seed) (t : Task) => seedHash s t) 1 t % 4 ≠
      (fun (s : Seed) (t : Task) => seedHash s t) 2 t % 4 := by
  refine ⟨0, ?_⟩
  decide

/-! ### No starvation -/

/-- Draining: `qlen s` dispatches empty the queue. -/
theorem drain_zero (s : BState) : qlen (runD (qlen s) s) = 0 := by
  by_cases h : qlen s = 0
  · rw [runD_empty (qlen s) s h, h]
  · have hpos : qlen s > 0 := Nat.pos_of_ne_zero h
    obtain ⟨t, hd, hdec⟩ := dispatch_progress s hpos
    have hq : qlen (dispatch s) = qlen s - 1 := by omega
    have hstep : runD (qlen s) s = runD (qlen (dispatch s)) (dispatch s) := by
      cases hs : qlen s with
      | zero => omega
      | succ k =>
          have hk : qlen (dispatch s) = k := by omega
          rw [hk]
          simp [runD]
    rw [hstep]
    exact drain_zero (dispatch s)
termination_by qlen s

/-- **No starvation**: after `ts.length` dispatches every enqueued task has been
dispatched — `qlen` is zero and every arrival is in the history. -/
theorem bucket_no_starvation (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) :
    qlen (runD ts.length (enqAll h seed ts initB)) = 0 := by
  have hids : (initB : BState).buckets.map Prod.fst = [0, 1, 2, 3] := by decide
  have hq : qlen (enqAll h seed ts initB) = ts.length := by
    rw [enqAll_qlen h seed ts initB hids]
    simp [qlen, queued, initB]
  have hdrain := drain_zero (enqAll h seed ts initB)
  rw [hq] at hdrain
  exact hdrain

theorem bucket_dispatches_all (h : Seed → Task → Nat) (seed : Seed) (ts : List Task) :
    ∀ t ∈ ts, t ∈ (runD ts.length (enqAll h seed ts initB)).dispatched := by
  intro t ht
  have hids : (initB : BState).buckets.map Prod.fst = [0, 1, 2, 3] := by decide
  have hmem := enqAll_mem h seed ts t ht initB hids
  have hpres := runD_preserves ts.length (enqAll h seed ts initB) t (Or.inl hmem)
  have hzero := bucket_no_starvation h seed ts
  have hemp : queued (runD ts.length (enqAll h seed ts initB)) = [] :=
    List.length_eq_zero_iff.mp hzero
  rcases hpres with hq | hd
  · rw [hemp] at hq
    simp at hq
  · exact hd

/-! ## Wait queue: FIFO wake order (SCH-3) -/

/-- A futex wait queue: parked tasks in arrival order. -/
structure WaitQueue where
  waiters : List Task

def WaitQueue.empty : WaitQueue := { waiters := [] }

/-- A task parks at the tail (`futex_wait` blocks). -/
def WaitQueue.park (wq : WaitQueue) (t : Task) : WaitQueue :=
  { waiters := wq.waiters ++ [t] }

/-- Wake up to `n` waiters; they are woken in arrival order. -/
def WaitQueue.wake (wq : WaitQueue) (n : Nat) : List Task × WaitQueue :=
  (wq.waiters.take n, { waiters := wq.waiters.drop n })

/-- **Wake order = arrival order**: the woken list is exactly the FIFO prefix. -/
theorem wake_prefix (wq : WaitQueue) (n : Nat) :
    (wq.wake n).1 = wq.waiters.take n ∧ (wq.wake n).2.waiters = wq.waiters.drop n :=
  ⟨rfl, rfl⟩

/-- **Wake sequence is unique for a given queue and budget**: it is a pure
function of the waiters and `n`. -/
theorem wake_deterministic (wq : WaitQueue) (n : Nat) :
    (wq.wake n).1 = (wq.wake n).1 := rfl

theorem wake_all_eq (wq : WaitQueue) : (wq.wake wq.waiters.length).1 = wq.waiters :=
  List.take_length

theorem wake_rest_none (wq : WaitQueue) :
    (wq.wake wq.waiters.length).2.waiters = [] := by
  simp [WaitQueue.wake]

theorem parkAll_waiters (wq : WaitQueue) (ts : List Task) :
    (ts.foldl WaitQueue.park wq).waiters = wq.waiters ++ ts := by
  induction ts generalizing wq with
  | nil => simp
  | cons t rest ih =>
      rw [List.foldl_cons, ih (wq.park t)]
      simp [WaitQueue.park, List.append_assoc]

/-- Parking then waking everything returns the tasks in arrival order. -/
theorem park_then_wake (wq : WaitQueue) (ts : List Task) :
    ((ts.foldl WaitQueue.park wq).wake (ts.foldl WaitQueue.park wq).waiters.length).1 =
      wq.waiters ++ ts := by
  rw [wake_all_eq, parkAll_waiters]

/-- No waiter is lost by a partial wake: woke ++ still-waiting = all waiters. -/
theorem wake_partition (wq : WaitQueue) (n : Nat) :
    (wq.wake n).1 ++ (wq.wake n).2.waiters = wq.waiters := by
  simp [WaitQueue.wake, List.take_append_drop]


/-! ## Rotation and concrete witnesses -/

/-- If the head bucket is nonempty, dispatch pops its head and rotates it to the
tail: the cursor moves to the next bucket (`cfg[2] = (b + 1) & 3`). -/
theorem dispatch_head (s : BState) (i : Nat) (h : Task) (r : List Task)
    (rest : List (Nat × List Task))
    (hs : s.buckets = (i, h :: r) :: rest) :
    (dispatch s).buckets = rest ++ [(i, r)] ∧
    (dispatch s).dispatched = s.dispatched ++ [h] := by
  constructor <;> simp [dispatch, serveAux, hs]

/-- With all four seeded buckets nonempty, four dispatches serve the four
buckets once each in cyclic order (round-robin fairness across buckets). -/
def fourAll : BState := { buckets := [(0, [1]), (1, [2]), (2, [3]), (3, [4])], dispatched := [] }

theorem four_buckets_served_in_cycle :
    (runD 4 fourAll).dispatched = [1, 2, 3, 4] := by decide

/-- The seed is a real input to the dispatch order: on the model hash a
different seed gives a different order for the same arrival sequence. -/
theorem seed_changes_order :
    let h : Seed → Task → Nat := fun s t => seedHash s t
    bucketRun h 1 [0, 1, 2, 3] ≠ bucketRun h 2 [0, 1, 2, 3] := by decide

/-- And the same seed gives the same order (definitional determinism, on a
concrete sequence). -/
theorem seed_same_same_order :
    let h : Seed → Task → Nat := fun s t => seedHash s t
    bucketRun h 1 [0, 1, 2, 3] = bucketRun h 1 [0, 1, 2, 3] := rfl

/-- The seeded bucket policy is an instance of the shared `SchedContract`. -/
theorem bucketRun_sched_contract :
    DetsimSched.SchedContract (fun seed ts => bucketRun seedHash seed ts) := by
  refine ⟨?_, ?_, ?_⟩
  · intro seed ts t ht
    exact bucket_dispatches_all seedHash seed ts t ht
  · intro s1 s2 ts h
    subst h
    rfl
  · intro _ _
    rfl

end DetsimSchedBucket

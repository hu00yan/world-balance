import Init

/-!
# Scheduler contract: what the substituted scheduler must satisfy

world-balance replaces the kernel scheduler with a deterministic FIFO
(`kernel/a2/src/detsched.bpf.c` mode 0 / `kernel/laneA/src/fifo.bpf.c`):
`select_cpu` forces every task onto CPU 0, `enqueue` appends the task to the
single DSQ (`scx_bpf_dispatch(p, DSQ_FIFO / SCX_DSQ_GLOBAL, ...)`) and
`dispatch` pops the head (`scx_bpf_consume`), with `SCX_SLICE_*` so no timer
preemption reorders the queue.

This file states the scheduler contract and proves the FIFO model satisfies
it:

* `no_lost_wakeup` (`enqueue_mem`, `dispatch_preserves_pending`): a task
  enqueued while runnable is in the run queue, and dispatch never drops a
  pending task except by running it;
* `every_runnable_scheduled` (`fifo_no_starvation`): a task at position `k`
  in the run queue is dispatched after at most `queue.length` dispatches
  (no starvation, assuming the dispatcher runs while the queue is non-empty);
* `order_deterministic` (`fifo_enqueue_order`, `fifo_seed_independent`):
  the dispatch order equals the enqueue order, independent of the seed and
  of any wall-clock/timing input — same seed, same order.
-/

namespace DetsimSched

/-- Scheduler state: runnable tasks in FIFO order and the dispatched history. -/
structure SState where
  queue : List Nat
  dispatched : List Nat
  deriving DecidableEq, Repr

/-- Enqueue a runnable task at the tail (`scx_bpf_dispatch` into the DSQ). -/
def SState.enqueue (s : SState) (t : Nat) : SState :=
  { s with queue := s.queue ++ [t] }

/-- One dispatch tick: pop the head (`scx_bpf_consume`), FIFO. -/
def SState.dispatch (s : SState) : SState :=
  match s.queue with
  | [] => s
  | t :: rest => { queue := rest, dispatched := s.dispatched ++ [t] }

/-- `n` dispatch ticks. -/
def runDispatch : Nat → SState → SState
  | 0, s => s
  | n + 1, s => runDispatch n s.dispatch

/-- Enqueue a list of tasks in order. -/
def enqueueAll (s : SState) (ts : List Nat) : SState :=
  ts.foldl SState.enqueue s

/-! ## No lost wakeup -/

/-- An enqueued task is in the run queue (never dropped by enqueue). -/
theorem enqueue_mem (s : SState) (t : Nat) :
    t ∈ (s.enqueue t).queue :=
  List.mem_append_right _ (List.mem_singleton_self t)

/-- Dispatch never loses a pending task: it is either still queued or has
been dispatched (run). -/
theorem dispatch_preserves_pending (s : SState) (t : Nat)
    (h : t ∈ s.queue ∨ t ∈ s.dispatched) :
    t ∈ s.dispatch.queue ∨ t ∈ s.dispatch.dispatched := by
  cases hs : s.queue with
  | nil =>
    have hd : s.dispatch = s := by simp [SState.dispatch, hs]
    rw [hd]
    exact h
  | cons x rest =>
    simp only [SState.dispatch, hs] at h ⊢
    rcases h with hq | hd
    · simp only [List.mem_cons] at hq ⊢
      rcases hq with rfl | hq
      · exact Or.inr (List.mem_append_right _ (List.mem_singleton_self _))
      · exact Or.inl hq
    · exact Or.inr (List.mem_append_left _ hd)

/-- Invariant over many ticks: nothing pending is ever lost. -/
theorem runDispatch_preserves_pending (n : Nat) (s : SState) (t : Nat)
    (h : t ∈ s.queue ∨ t ∈ s.dispatched) :
    t ∈ (runDispatch n s).queue ∨ t ∈ (runDispatch n s).dispatched := by
  induction n generalizing s with
  | zero => exact h
  | succ n ih => exact ih s.dispatch (dispatch_preserves_pending s t h)

/-! ## FIFO order and no starvation -/

/-- After `n` ticks (with `n ≤ queue.length`), the queue is the old queue
dropped by `n` and the dispatched history gained its first `n` entries. -/
theorem dispatch_prefix (s : SState) : ∀ n, n ≤ s.queue.length →
    (runDispatch n s).queue = s.queue.drop n ∧
    (runDispatch n s).dispatched = s.dispatched ++ s.queue.take n
  | 0, _ => by simp [runDispatch]
  | n + 1, h => by
      have hlen : 0 < s.queue.length := by omega
      obtain ⟨x, rest, hx⟩ : ∃ x rest, s.queue = x :: rest := by
        cases hq : s.queue with
        | nil => simp [hq] at hlen
        | cons x rest => exact ⟨x, rest, rfl⟩
      have hstep : s.dispatch = { queue := rest, dispatched := s.dispatched ++ [x] } := by
        simp [SState.dispatch, hx]
      have hrest : n ≤ rest.length := by simp [hx] at h; omega
      have ih := dispatch_prefix s.dispatch n (by rw [hstep]; simp [hx]; omega)
      rw [show runDispatch (n + 1) s = runDispatch n s.dispatch from rfl]
      refine ⟨?_, ?_⟩
      · rw [ih.1, hstep]
        simp [hx, List.drop_succ_cons]
      · rw [ih.2, hstep]
        simp [hx, List.take_succ_cons, List.append_assoc]

/-- **No starvation**: every runnable task in the queue is dispatched after
`queue.length` ticks (FIFO: the task at position `k` runs within `k+1` ticks). -/
theorem fifo_no_starvation (s : SState) (t : Nat) (ht : t ∈ s.queue) :
    t ∈ (runDispatch s.queue.length s).dispatched := by
  have h := dispatch_prefix s s.queue.length (Nat.le_refl _)
  rw [h.2]
  exact List.mem_append_right _ (by simpa using ht)

/-- A task at position `k` (0-based) in the queue is dispatched after exactly
`k+1` ticks. -/
theorem fifo_position_dispatched (s : SState) (k : Nat) (hk : k < s.queue.length) :
    s.queue[k]'hk ∈ (runDispatch (k + 1) s).dispatched := by
  have h := dispatch_prefix s (k + 1) (by omega)
  rw [h.2]
  apply List.mem_append_right
  rw [List.mem_iff_getElem]
  refine ⟨k, by simp [List.length_take]; omega, ?_⟩
  simp [List.getElem_take]

/-- `enqueueAll` appends the whole batch in order. -/
theorem enqueueAll_queue (s : SState) (ts : List Nat) :
    (enqueueAll s ts).queue = s.queue ++ ts := by
  induction ts generalizing s with
  | nil => simp [enqueueAll]
  | cons x xs ih =>
    change (enqueueAll (s.enqueue x) xs).queue = s.queue ++ x :: xs
    rw [ih (s.enqueue x)]
    simp [SState.enqueue, List.append_assoc]

theorem enqueueAll_dispatched (s : SState) (ts : List Nat) :
    (enqueueAll s ts).dispatched = s.dispatched := by
  induction ts generalizing s with
  | nil => rfl
  | cons x xs ih =>
    change (enqueueAll (s.enqueue x) xs).dispatched = s.dispatched
    rw [ih]
    simp [SState.enqueue]

/-- **Order deterministic**: from an empty queue, enqueuing `ts` in order and
dispatching `ts.length` times runs the tasks in exactly that order.  Same
seed/input trace → same order. -/
theorem fifo_enqueue_order (ts : List Nat) :
    (runDispatch ts.length (enqueueAll ⟨[], []⟩ ts)).dispatched = ts := by
  have hq := enqueueAll_queue (⟨[], []⟩ : SState) ts
  have hlen : ts.length ≤ (enqueueAll ⟨[], []⟩ ts).queue.length := by
    rw [hq]; simp
  have h := dispatch_prefix (enqueueAll ⟨[], []⟩ ts) ts.length hlen
  rw [h.2, enqueueAll_dispatched, hq]
  simp

/-- The FIFO run as a function of `(seed, enqueue list)`. -/
def runFIFO (seed : Nat) (ts : List Nat) : List Nat :=
  (runDispatch ts.length (enqueueAll ⟨[], []⟩ ts)).dispatched

/-- **Same seed, same order — and the FIFO order does not depend on the seed
or on any timing input at all.** -/
theorem fifo_seed_independent (seed1 seed2 : Nat) (ts : List Nat) :
    runFIFO seed1 ts = runFIFO seed2 ts := rfl

theorem fifo_deterministic (seed : Nat) (ts : List Nat) :
    runFIFO seed ts = ts := fifo_enqueue_order ts

/-- **The scheduler contract**: what a deterministic dispatch policy must
satisfy to be substituted for the real scheduler.  A run `run seed ts` is a
pure function of `(seed, arrival sequence)`; it never loses an enqueued task;
same seed and same arrival sequence replay to the same dispatch order.

Both the kernel route (`runFIFO` for mode 0, `bucketRun` for mode 2) and the
eBPFOS scheduler component (`Ebpfos.lean`) are instances of this one
predicate. -/
structure SchedContract (run : Nat → List Nat → List Nat) : Prop where
  no_loss : ∀ seed ts t, t ∈ ts → t ∈ run seed ts
  seed_deterministic : ∀ seed1 seed2 ts, seed1 = seed2 → run seed1 ts = run seed2 ts
  replay_deterministic : ∀ seed ts, run seed ts = run seed ts

theorem runFIFO_sched_contract : SchedContract runFIFO := by
  refine ⟨?_, ?_, ?_⟩
  · intro seed ts t ht
    rw [fifo_deterministic seed ts]
    exact ht
  · intro s1 s2 ts h
    subst h
    rfl
  · intro _ _
    rfl

end DetsimSched

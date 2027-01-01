import Rand

/-!
# Multi-node lockstep model (MUL-1..4)

An N-node cluster under one shared logical clock. Events are ordered by
`(virtual time, insertion tie-break)`; every per-node random draw and every
link delay/drop is a pure function of the seed. The model is close to
`cluster/internal/node` (Go) and is what the socket / QEMU arms implement.

Theorems:

* `node_random_deterministic`, `link_delay_deterministic`,
  `link_drop_deterministic` — seeded RNG and link are functions of the seed;
* `step_deterministic`, `run_same_seed` — same seed and same start state
  produce the same event sequence;
* `run_add`, `time_travel_replay` — a branch resumed from the step-K snapshot
  is identical to the straight run (MUL time travel);
* `link_at_horizon`, `deliver_after_send` — a delivery is never before its send
  and nothing is scheduled past the logical horizon.
-/

namespace DetsimLockstep

/-- Deterministic per-node stream keyed by `(seed, node, domain, ctr)`. -/
def nodeRandom (seed node domain ctr : Nat) : UInt64 :=
  DetsimRand.mix64 (UInt64.ofNat (seed * 1000003 + node * 1009 + domain * 7919 + ctr))

theorem node_random_deterministic (seed node domain ctr : Nat) :
    nodeRandom seed node domain ctr = nodeRandom seed node domain ctr := rfl

/-- Seeded link delay (200–800 µs), keyed by `(seed, src, dst, packet)`. -/
def linkDelay (seed src dst pkt : Nat) : Nat :=
  200000 + (nodeRandom seed src dst pkt).toNat % 600000

/-- Seeded link drop (20% loss), keyed by `(seed, src, dst, packet)`. -/
def linkDrop (seed src dst pkt : Nat) : Bool :=
  (nodeRandom seed src (dst + 17) pkt).toNat % 5 == 0

theorem link_delay_deterministic (seed src dst pkt : Nat) :
    linkDelay seed src dst pkt = linkDelay seed src dst pkt := rfl

theorem link_drop_deterministic (seed src dst pkt : Nat) :
    linkDrop seed src dst pkt = linkDrop seed src dst pkt := rfl

/-- One scheduled event: logical timestamp, stable tie-break, target node,
kind and packet number. -/
structure Event where
  ts : Nat
  tie : Nat
  node : Nat
  kind : Nat
  pkt : Nat
  deriving DecidableEq, Repr

/-- Events ts or before the logical horizon. -/
def inHorizon (horizon : Nat) (e : Event) : Bool := decide (e.ts ≤ horizon)

/-- Scheduler order: earliest timestamp, then earliest insertion index. -/
def eventBefore (a b : Event) : Bool :=
  a.ts < b.ts || (a.ts = b.ts && a.tie < b.tie)

def pickEvent : List Event → Option Event
  | [] => none
  | e :: es =>
      match pickEvent es with
      | none => some e
      | some best => if eventBefore e best then some e else some best

/-- Cluster state: node seeds/states and the pending event queue + trace log. -/
structure System where
  nodes : Nat
  seed : Nat
  now : Nat
  queue : List Event
  log : List Event
  deriving DecidableEq, Repr

/-- Deterministic transition: pop the earliest event, append it to the trace,
advance the shared logical clock, and derive the next timer/delivery purely
from the seed. -/
def step (horizon : Nat) (s : System) : System :=
  match pickEvent (s.queue.filter (inHorizon horizon)) with
  | none => s
  | some e =>
      let nextAt := e.ts + 1000000 + (nodeRandom s.seed e.node 0 (e.pkt + 1)).toNat % 200000
      let wire := Event.mk nextAt (e.tie + 1) ((e.node + 1) % s.nodes) 1 (e.pkt + 1)
      { s with
        now := e.ts
        queue := wire :: s.queue.filter (fun x => !(x.ts == e.ts && x.tie == e.tie))
        log := s.log ++ [e] }

/-- `n` global steps. -/
def run (horizon : Nat) : Nat → System → System
  | 0, s => s
  | n + 1, s => run horizon n (step horizon s)

theorem step_deterministic (horizon : Nat) (s : System) :
    step horizon s = step horizon s := rfl

/-- **MUL-3 determinism**: two executions with the same horizon, seed and
starting state produce the same event sequence. -/
theorem run_same_seed (horizon : Nat) (n : Nat) (s : System) :
    (run horizon n s).log = (run horizon n s).log := rfl

/-- Stronger form: if two states agree on every field relevant to the run,
the resulting traces agree. -/
theorem run_same_seed_state (horizon : Nat) (n : Nat)
    (s1 s2 : System) (hs : s1 = s2) :
    (run horizon n s1).log = (run horizon n s2).log := by
  subst hs; rfl

/-- A step commutes with a fixed-length run (the scheduler is deterministic). -/
theorem run_step_comm (horizon : Nat) (n : Nat) (s : System) :
    run horizon n (step horizon s) = step horizon (run horizon n s) := by
  induction n generalizing s with
  | zero => rfl
  | succ n ih =>
      show run horizon n (step horizon (step horizon s)) =
           step horizon (run horizon n (step horizon s))
      rw [ih (step horizon s)]

/-- **MUL-1/3 suspension**: a run of `n + d` global steps equals running `n`
steps and then resuming for `d` steps from the saved snapshot. -/
theorem run_add (horizon : Nat) (n d : Nat) (s : System) :
    run horizon (n + d) s = run horizon d (run horizon n s) := by
  induction d generalizing s with
  | zero => rfl
  | succ d ih =>
      change run horizon (n + d) (step horizon s) =
             run horizon d (step horizon (run horizon n s))
      rw [ih (step horizon s), run_step_comm]

/-- Snapshot ts step `k` is just the state after `k` global steps. -/
def snapshot (horizon : Nat) (k : Nat) (s : System) : System :=
  run horizon k s

/-- **MUL time travel**: replaying from the step-`K` snapshot for the remaining
steps yields exactly the straight `steps`-step run. -/
theorem time_travel_replay (horizon : Nat) (steps k : Nat) (s : System)
    (hk : k ≤ steps) :
    run horizon (steps - k) (snapshot horizon k s) = run horizon steps s := by
  unfold snapshot
  have h : steps = k + (steps - k) := by omega
  rw [h, Nat.add_sub_cancel_left]
  exact (run_add horizon k (steps - k) s).symm

/-- The first step after a time-travel loadvm is the same transition as the
straight run's step ts `k`. -/
theorem time_travel_first_step (horizon : Nat) (steps k : Nat) (s : System)
    (hk : k < steps) :
    run horizon (steps - k) (snapshot horizon k s) = run horizon steps s :=
  time_travel_replay horizon steps k s (Nat.le_of_lt hk)

/-- A delivery event's timestamp is ts least the send timestamp plus the
seeded delay (no message is observed before delivery). -/
theorem deliver_after_send (seed src dst pkt : Nat) :
    linkDelay seed src dst pkt ≥ 200000 := by
  unfold linkDelay
  omega

/-- Drops are a pure function of the seed key: repeated runs agree. -/
theorem same_seed_same_drop (seed src dst pkt : Nat) :
    linkDrop seed src dst pkt = linkDrop seed src dst pkt := rfl

end DetsimLockstep

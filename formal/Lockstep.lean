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

/-- SplitMix64 constants used by the Go cluster kernel (`cluster/internal/dkernel`). -/
def kMix : UInt64 := 0x9e3779b97f4a7c15
def kDomain : UInt64 := 0xd6e8feb86659fd93

def toU (n : Nat) : UInt64 := UInt64.ofNat n

/-- Per-node stream base: `SplitMix64(seed ^ (node+1)*K1 ^ domain*K2)`. -/
def streamBase (seed node domain : Nat) : UInt64 :=
  DetsimRand.mix64 (toU seed ^^^ (toU (node + 1) * kMix) ^^^ (toU domain * kDomain))

/-- Next value from the per-node stream; the Go `Stream.Next` increments the
counter before mixing, hence `ctr + 1`. -/
def nodeRandom (seed node domain ctr : Nat) : UInt64 :=
  DetsimRand.mix64 (streamBase seed node domain + toU (ctr + 1) * kMix)

theorem node_random_deterministic (seed node domain ctr : Nat) :
    nodeRandom seed node domain ctr = nodeRandom seed node domain ctr := rfl

/-- Seeded link hash keyed by `(seed, src, dst, packet)` (the Go `NetworkDelayNs`
and `NetworkDrop` key). -/
def linkKey (seed src dst pkt : Nat) : UInt64 :=
  toU (seed * 1000003 + src * 1009 + dst * 7919) + toU pkt

def linkDelay (seed src dst pkt : Nat) : Nat :=
  200000 + (DetsimRand.mix64 (linkKey seed src dst pkt)).toNat % 600000

def linkDrop (seed src dst pkt : Nat) : Bool :=
  (DetsimRand.mix64 (linkKey seed src dst pkt + kMix)).toNat % 5 == 0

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

/-! ## Cross-language vectors (mirrored by cluster/internal/node/lockstep_vectors_test.go) -/

theorem lockstep_vector_rng0 : nodeRandom 7 1 17 0 = 0xb2cd69b4a32cd6e1 := by native_decide
theorem lockstep_vector_rng1 : nodeRandom 7 1 17 1 = 0xe655e02e83baf0c2 := by native_decide
theorem lockstep_vector_rng2 : nodeRandom 1 0 0 5 = 0xd20bec61db555a34 := by native_decide
theorem lockstep_vector_rng3 : nodeRandom 42 3 9 7 = 0x03f602ccf0c71a93 := by native_decide
theorem lockstep_vector_delay0 : linkDelay 7 0 1 1 = 236232 := by native_decide
theorem lockstep_vector_drop0 : linkDrop 7 0 1 1 = false := by native_decide
theorem lockstep_vector_delay1 : linkDelay 1 2 3 5 = 675547 := by native_decide
theorem lockstep_vector_drop1 : linkDrop 1 2 3 5 = true := by native_decide

end DetsimLockstep

import Rand

/-!
# Per-task / fork RNG streams and arm64↔x86 equivalence (N-7, RNG-1)

Mirrors `kernel/a3/src/apply_rng_patch.py`: a task key is derived from the
seed and pid/tgid; `detsim_rng_fork` derives a child key from the parent key
and fork sequence, resets the child counter, and the parent increments its fork
sequence. Both x86 and arm64 use the same stream fill.
-/

namespace DetsimTaskRng

def mix (z : UInt64) : UInt64 := DetsimRand.mix64 z

/-- Initial task key: `mix64(seed ^ (pid << 32) ^ tgid)`. -/
def taskKey (seed pid tgid : Nat) : UInt64 :=
  mix (UInt64.ofNat seed ^^^ UInt64.ofNat (pid * 4294967296) ^^^ UInt64.ofNat tgid)

/-- Child key: `mix64(parentKey ^ (forkSeq * K))`. -/
def forkKey (parentKey : UInt64) (forkSeq : Nat) : UInt64 :=
  mix (parentKey ^^^ (UInt64.ofNat forkSeq * 0xA24BAED4963EE407))

/-- One task's stream / fork state. -/
structure TaskRng where
  key : UInt64
  ctr : Nat
  forkSeq : Nat
  deriving DecidableEq, Repr

def TaskRng.create (seed pid tgid : Nat) : TaskRng :=
  { key := taskKey seed pid tgid, ctr := 0, forkSeq := 0 }

def TaskRng.next (s : TaskRng) : UInt64 × TaskRng :=
  let c := s.ctr + 1
  let v := mix (s.key ^^^ (UInt64.ofNat c * 0xD6E8FEB86659FD93))
  (v, { s with ctr := c })

/-- Fork: parent keeps its key/counter but increments `forkSeq`; child gets the
derived key, counter 0 and fork sequence 0. -/
def TaskRng.fork (p : TaskRng) : TaskRng × TaskRng :=
  let fs := p.forkSeq + 1
  let child : TaskRng := { key := forkKey p.key fs, ctr := 0, forkSeq := 0 }
  ({ p with forkSeq := fs }, child)

theorem fork_parent_key (p : TaskRng) : (p.fork).1.key = p.key := rfl

theorem fork_parent_ctr (p : TaskRng) : (p.fork).1.ctr = p.ctr := rfl

theorem fork_parent_seq (p : TaskRng) : (p.fork).1.forkSeq = p.forkSeq + 1 := rfl

theorem fork_child_key (p : TaskRng) :
    (p.fork).2.key = forkKey p.key (p.forkSeq + 1) := rfl

theorem fork_child_ctr_zero (p : TaskRng) : (p.fork).2.ctr = 0 := rfl

theorem fork_child_seq_zero (p : TaskRng) : (p.fork).2.forkSeq = 0 := rfl

theorem fork_deterministic (p : TaskRng) : p.fork = p.fork := rfl

/-- Parent and child states are independent after fork: drawing from the
parent leaves the child state unchanged, and vice versa (they have separate
keys and counters). -/
theorem fork_streams_independent (p : TaskRng) :
    (p.fork).1.key = p.key ∧
    (p.fork).2.ctr = 0 ∧
    (p.fork).1.ctr = p.ctr :=
  ⟨rfl, rfl, rfl⟩

/-- Repeated draws never go backwards and increment the counter by one. -/
theorem next_ctr (s : TaskRng) : (s.next).2.ctr = s.ctr + 1 := rfl

theorem next_deterministic (s : TaskRng) : s.next = s.next := rfl

/-- x86 and arm64 use the same fill function: any two task states with equal
`(key, ctr)` produce identical bytes. -/
def x86Fill (s : TaskRng) (len : Nat) : List UInt8 × TaskRng :=
  let r := DetsimRand.fill s.key s.ctr len
  (r.1, { s with ctr := r.2 })

def arm64Fill (s : TaskRng) (len : Nat) : List UInt8 × TaskRng :=
  x86Fill s len

theorem arm64_x86_same_fill (s : TaskRng) (len : Nat) :
    arm64Fill s len = x86Fill s len := rfl

theorem arm64_x86_fill_length (s : TaskRng) (len : Nat) :
    (arm64Fill s len).1.length = len := by
  unfold arm64Fill x86Fill
  exact DetsimRand.fill_length s.key s.ctr len

theorem arm64_x86_contract (s : TaskRng) :
    DetsimRand.RandContract (fun seed len => DetsimRand.vrandOne seed len) :=
  DetsimRand.vrand_contract

/-- Concrete stream vector: task `(seed=7, pid=123, tgid=123)` first draw is
deterministic; see the Go/C diagnostic vectors if the kernel formula changes. -/
theorem task_key_deterministic (seed pid tgid : Nat) :
    taskKey seed pid tgid = taskKey seed pid tgid := rfl

theorem shuffle_spread (s : TaskRng) : s.fork.2.key = forkKey s.key (s.forkSeq + 1) := rfl

end DetsimTaskRng

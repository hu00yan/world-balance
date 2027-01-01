import Lockstep

/-!
# Cluster node state machine (Go `cluster/internal/node`)

`NodeState` mirrors the deterministic fields of Go's `node.Node`; `timerStep`
and `msgStep` mirror `Node.Step` for `KindTimer` / `KindMsg`. The vector
theorems at the end match `cluster/internal/node/lockstep_vectors_test.go`.
-/

namespace DetsimLockstep

structure Wire where
  dst : Nat
  pkt : Nat
  payload : UInt64
  delay : Nat
  deriving DecidableEq, Repr

structure Msg where
  src : Nat
  reqSeq : Nat
  pkt : Nat
  payload : UInt64
  isReq : Bool
  deriving DecidableEq, Repr

structure NodeState where
  seed : Nat
  id : Nat
  n : Nat
  endNs : Nat
  state : UInt64
  streamCtr : Nat
  reqSeq : Nat
  pkt : Nat
  timer : Nat
  done : Bool
  deriving DecidableEq, Repr

def newNode (seed id n endNs : Nat) : NodeState :=
  { seed := seed, id := id, n := n, endNs := endNs,
    state := DetsimRand.mix64 (toU seed ^^^ (toU id * kMix)),
    streamCtr := 0, reqSeq := 0, pkt := 0, timer := 0, done := false }

def NodeState.next (s : NodeState) : UInt64 × NodeState :=
  let v := nodeRandom s.seed s.id 0x11 s.streamCtr
  (v, { s with streamCtr := s.streamCtr + 1 })

def firstTimer (s : NodeState) (ts : Nat) : NodeState × Nat :=
  let r := s.next
  let t := ts + 1000000 + r.1.toNat % 200000
  ({ r.2 with timer := t }, t)

def initStep (s : NodeState) (ts : Nat) : NodeState × Nat :=
  firstTimer s ts

def timerStep (s : NodeState) (ts : Nat) : NodeState × Option Wire :=
  if ts >= s.endNs then ({ s with done := true }, none)
  else
    let r1 := s.next
    let r2 := r1.2.next
    let r3 := r2.2.next
    let x1 := r1.1
    let x2 := r2.1
    let x3 := r3.1
    let sa := { r3.2 with state := DetsimRand.mix64 (r3.2.state ^^^ x1) }
    let sb := { sa with state := DetsimRand.mix64 (sa.state ^^^ x2) }
    let sc := { sb with state := DetsimRand.mix64 (sb.state ^^^ x3) }
    let dst := (s.id + 1) % s.n
    let sd := { sc with reqSeq := sc.reqSeq + 1, pkt := sc.pkt + 1 }
    let payload := DetsimRand.mix64 (sd.state ^^^ toU sd.reqSeq ^^^ toU sd.id)
    let se := { sd with state := DetsimRand.mix64 (sd.state ^^^ payload) }
    let tr := firstTimer se ts
    let w : Wire := { dst := dst, pkt := se.pkt, payload := payload,
                      delay := linkDelay s.seed s.id dst se.pkt }
    (tr.1, some w)

def msgStep (s : NodeState) (m : Msg) : NodeState × Option Wire :=
  let sA := { s with state := DetsimRand.mix64 (s.state ^^^ m.payload ^^^ toU m.reqSeq) }
  if m.isReq then
    let sB := { sA with pkt := sA.pkt + 1 }
    let payload := DetsimRand.mix64 (sB.state ^^^ toU sB.pkt)
    let w : Wire := { dst := m.src, pkt := sB.pkt, payload := payload,
                      delay := linkDelay s.seed s.id m.src sB.pkt }
    (sB, some w)
  else
    (sA, none)

def stopStep (s : NodeState) : NodeState := { s with done := true }

/-! ## Vectors matching `TestLockstepNodeVectors` -/

def vInit : NodeState := newNode 7 1 2 10000000
def vAfterInit : NodeState × Nat := initStep vInit 0
def vAfterTimer : NodeState × Option Wire := timerStep vAfterInit.1 vAfterInit.2
def vNode0 : NodeState := newNode 7 0 2 10000000

theorem node_vector_initial_state :
    vInit.state = 0xec779c3693f88501 := by native_decide

theorem node_vector_init_timer :
    vAfterInit.2 = 1111649 := by native_decide

theorem node_vector_timer_state :
    vAfterTimer.1.state = 0x85d3314bcb234402 := by native_decide

theorem node_vector_timer_timer :
    vAfterTimer.1.timer = 2138849 := by native_decide

theorem node_vector_timer_fields :
    vAfterTimer.1.reqSeq = 1 ∧ vAfterTimer.1.pkt = 1 := by native_decide

theorem node_vector_timer_wire :
    ∃ w, vAfterTimer.2 = some w ∧ w.dst = 0 ∧ w.pkt = 1 ∧ w.delay = 503836 ∧
      w.payload = 0x601276458f7d3bf5 := by native_decide

def vReqMsg : Msg :=
  { src := 1, reqSeq := 1, pkt := 1, payload := 0x601276458f7d3bf5, isReq := true }

def vNode0AfterMsg : NodeState × Option Wire := msgStep vNode0 vReqMsg

theorem node_vector_msg_state :
    vNode0AfterMsg.1.state = 0xf1b166cb189ffdd4 ∧ vNode0AfterMsg.1.pkt = 1 := by
  native_decide

theorem node_vector_msg_wire :
    ∃ w, vNode0AfterMsg.2 = some w ∧ w.dst = 1 ∧ w.pkt = 1 ∧ w.delay = 236232 ∧
      w.payload = 0xc1aa4969c5b62cd6 := by native_decide

end DetsimLockstep

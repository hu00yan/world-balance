package node

import (
	"testing"

	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
)

func streamAt(seed uint64, node int, domain uint64, ctr int) uint64 {
	st := dkernel.NewStream(seed, node, domain)
	var x uint64
	for i := 0; i <= ctr; i++ {
		x = st.Next()
	}
	return x
}

// These vectors are the same constants proved in formal/Lockstep.lean
// (lockstep_vector_*). If either side changes, one of the two tests fails.
func TestLockstepVectors(t *testing.T) {
	rng := []struct {
		seed, domain uint64
		node, ctr    int
		want         uint64
	}{
		{7, 17, 1, 0, 0xb2cd69b4a32cd6e1},
		{7, 17, 1, 1, 0xe655e02e83baf0c2},
		{1, 0, 0, 5, 0xd20bec61db555a34},
		{42, 9, 3, 7, 0x03f602ccf0c71a93},
	}
	for _, v := range rng {
		if got := streamAt(v.seed, v.node, v.domain, v.ctr); got != v.want {
			t.Fatalf("nodeRandom(%d,%d,%d,%d)=%016x want %016x",
				v.seed, v.node, v.domain, v.ctr, got, v.want)
		}
	}
	link := []struct {
		seed       uint64
		src, dst   int
		pkt        uint64
		delay      int64
		drop       bool
	}{
		{7, 0, 1, 1, 236232, false},
		{1, 2, 3, 5, 675547, true},
	}
	for _, v := range link {
		if got := NetworkDelayNs(v.seed, v.src, v.dst, v.pkt); got != v.delay {
			t.Fatalf("delay(%d,%d,%d,%d)=%d want %d", v.seed, v.src, v.dst, v.pkt, got, v.delay)
		}
		if got := NetworkDrop(v.seed, v.src, v.dst, v.pkt); got != v.drop {
			t.Fatalf("drop(%d,%d,%d,%d)=%v want %v", v.seed, v.src, v.dst, v.pkt, got, v.drop)
		}
	}
}

func TestLockstepStepDeterministic(t *testing.T) {
	mk := func() *Node {
		return New(Config{Seed: 7, ID: 1, N: 2, EndNs: 100_000_000})
	}
	a, b := mk(), mk()
	for i := 0; i < 4; i++ {
		in := StepIn{At: int64(i) * 1_000_000, Kind: KindTimer}
		oa := a.Step(in)
		ob := b.Step(in)
		if oa.TimerAt != ob.TimerAt || len(oa.Wires) != len(ob.Wires) {
			t.Fatalf("step %d differs", i)
		}
		for j := range oa.Wires {
			if oa.Wires[j] != ob.Wires[j] {
				t.Fatalf("wire %d step %d differs", j, i)
			}
		}
	}
	if a.trace.Text() != b.trace.Text() {
		t.Fatal("same-seed traces differ")
	}
}

func TestLockstepNodeVectors(t *testing.T) {
	n := New(Config{Seed: 7, ID: 1, N: 2, EndNs: 10000000})
	if n.state != 0xec779c3693f88501 {
		t.Fatalf("initial state=%016x", n.state)
	}
	_ = n.Step(StepIn{At: 0, Kind: KindInit})
	if n.timer != 1111649 {
		t.Fatalf("init timer=%d", n.timer)
	}
	out := n.Step(StepIn{At: n.timer, Kind: KindTimer})
	if n.state != 0x85d3314bcb234402 || n.timer != 2138849 || n.reqSeq != 1 || n.pkt != 1 {
		t.Fatalf("timer state=%016x timer=%d req=%d pkt=%d", n.state, n.timer, n.reqSeq, n.pkt)
	}
	if len(out.Wires) != 1 || out.Wires[0].Dst != 0 || out.Wires[0].Pkt != 1 ||
		out.Wires[0].DelayNs != 503836 || out.Wires[0].Msg.Payload != 0x601276458f7d3bf5 {
		t.Fatalf("timer wire=%+v", out.Wires)
	}
	n0 := New(Config{Seed: 7, ID: 0, N: 2, EndNs: 10000000})
	m := out.Wires[0].Msg
	o0 := n0.Step(StepIn{At: 1000000, Kind: KindMsg, Msg: &m})
	if n0.state != 0xf1b166cb189ffdd4 || n0.pkt != 1 || len(o0.Wires) != 1 ||
		o0.Wires[0].Dst != 1 || o0.Wires[0].Pkt != 1 || o0.Wires[0].DelayNs != 236232 ||
		o0.Wires[0].Msg.Payload != 0xc1aa4969c5b62cd6 {
		t.Fatalf("msg state=%016x pkt=%d wires=%+v", n0.state, n0.pkt, o0.Wires)
	}
}

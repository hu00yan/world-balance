package sim

import (
	"testing"

	"github.com/hu00yan/world-balance/cluster/internal/node"
)

type localActor struct{ n *node.Node }

func (a localActor) Step(in node.StepIn) node.StepOut { return a.n.Step(in) }

func run(seed uint64, n int, endNs int64) ([]uint64, []int) {
	nodes := make([]*node.Node, n)
	actors := make([]Actor, n)
	for i := 0; i < n; i++ {
		nodes[i] = node.New(node.Config{Seed: seed, ID: i, N: n, EndNs: endNs})
		actors[i] = localActor{n: nodes[i]}
	}
	New(seed, n, endNs, actors).Run()
	hashes := make([]uint64, n)
	events := make([]int, n)
	for i, nd := range nodes {
		hashes[i] = nd.Trace().FNV()
		events[i] = len(nd.Trace().Lines)
	}
	return hashes, events
}

func TestSameSeedSameTrace(t *testing.T) {
	h1, e1 := run(7, 2, 100_000_000)
	h2, e2 := run(7, 2, 100_000_000)
	for i := range h1 {
		if h1[i] != h2[i] {
			t.Fatalf("node %d hash differs: %016x vs %016x", i, h1[i], h2[i])
		}
		if e1[i] != e2[i] {
			t.Fatalf("node %d events differ: %d vs %d", i, e1[i], e2[i])
		}
	}
}

func TestDifferentSeedDifferentTrace(t *testing.T) {
	h7, _ := run(7, 2, 100_000_000)
	h8, _ := run(8, 2, 100_000_000)
	for i := range h7 {
		if h7[i] == h8[i] {
			t.Fatalf("node %d hash did not change with seed", i)
		}
	}
}

func TestScalingDeterministic(t *testing.T) {
	for _, n := range []int{4, 8} {
		h1, _ := run(7, n, 100_000_000)
		h2, _ := run(7, n, 100_000_000)
		for i := range h1 {
			if h1[i] != h2[i] {
				t.Fatalf("N=%d node %d hash differs", n, i)
			}
		}
	}
}

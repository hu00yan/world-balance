// Package sim is the single shared-clock scheduler. It owns the global event
// calendar (virtual nanoseconds) and the deterministic network model. In the
// single-process arm the actors are in-process Nodes; in the lockstep arm the
// actors are node processes reached over a socket, and this same calendar is
// the single logical clock they share.
package sim

import (
	"container/heap"

	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
	"github.com/hu00yan/world-balance/cluster/internal/node"
)

type Actor interface {
	Step(node.StepIn) node.StepOut
}

type Stats struct {
	Steps     int
	Sent      int
	Delivered int
	Dropped   int
	EndTimeNs int64
}

type evKind int

const (
	evTimer evKind = iota
	evMsg
)

type event struct {
	at   int64
	tie  uint64
	kind evKind
	dst  int
	msg  node.Msg
}

type evHeap []event

func (h evHeap) Len() int { return len(h) }
func (h evHeap) Less(i, j int) bool {
	if h[i].at != h[j].at {
		return h[i].at < h[j].at
	}
	return h[i].tie < h[j].tie
}
func (h evHeap) Swap(i, j int) { h[i], h[j] = h[j], h[i] }
func (h *evHeap) Push(x any)   { *h = append(*h, x.(event)) }
func (h *evHeap) Pop() any {
	old := *h
	n := len(old)
	e := old[n-1]
	*h = old[:n-1]
	return e
}

// Fault is a deterministic fault plan: for packets sourced from Node in the
// [FromNs, ToNs) window, drop with probability Pct/100 (100 = link down).
type Fault struct {
	Node   int
	Pct    int
	FromNs int64
	ToNs   int64
}

type Scheduler struct {
	Seed   uint64
	N      int
	EndNs  int64
	Actors []Actor
	Fault  Fault
	h      evHeap
	tie    uint64
	stats  Stats
}

func New(seed uint64, n int, endNs int64, actors []Actor) *Scheduler {
	return &Scheduler{Seed: seed, N: n, EndNs: endNs, Actors: actors, Fault: Fault{Node: -1}}
}

const faultSalt uint64 = 0x51ed270b

func faultDrop(seed uint64, src, dst int, pkt uint64, at int64, f Fault) bool {
	if f.Node < 0 || src != f.Node || f.Pct <= 0 || at < f.FromNs || at >= f.ToNs {
		return false
	}
	r := dkernel.SplitMix64(seed*1000003 + uint64(src)*1009 + uint64(dst)*7919 + pkt + faultSalt)
	return int(r%100) < f.Pct
}

func (s *Scheduler) push(e event) {
	if e.at >= s.EndNs {
		return
	}
	s.tie++
	e.tie = s.tie
	heap.Push(&s.h, e)
}

func (s *Scheduler) emit(at int64, src int, outs []node.Wire) {
	for _, w := range outs {
		s.stats.Sent++
		if node.NetworkDrop(s.Seed, src, w.Dst, w.Pkt) || faultDrop(s.Seed, src, w.Dst, w.Pkt, at, s.Fault) {
			s.stats.Dropped++
			continue
		}
		m := w.Msg
		s.push(event{at: at + w.DelayNs, kind: evMsg, dst: w.Dst, msg: m})
	}
}

func (s *Scheduler) Run() Stats {
	// Init every node at virtual time 0, in node-id order.
	for i, a := range s.Actors {
		out := a.Step(node.StepIn{At: 0, Kind: node.KindInit})
		s.stats.Steps++
		if out.TimerAt > 0 {
			s.push(event{at: out.TimerAt, kind: evTimer, dst: i})
		}
		s.emit(0, i, out.Wires)
	}

	for len(s.h) > 0 {
		e := heap.Pop(&s.h).(event)
		if e.at >= s.EndNs {
			break
		}
		switch e.kind {
		case evTimer:
			out := s.Actors[e.dst].Step(node.StepIn{At: e.at, Kind: node.KindTimer})
			s.stats.Steps++
			if out.Done {
				continue
			}
			if out.TimerAt > 0 {
				s.push(event{at: out.TimerAt, kind: evTimer, dst: e.dst})
			}
			s.emit(e.at, e.dst, out.Wires)
		case evMsg:
			out := s.Actors[e.dst].Step(node.StepIn{At: e.at, Kind: node.KindMsg, Msg: &e.msg})
			s.stats.Steps++
			s.stats.Delivered++
			if !out.Done {
				if out.TimerAt > 0 {
					s.push(event{at: out.TimerAt, kind: evTimer, dst: e.dst})
				}
				s.emit(e.at, e.dst, out.Wires)
			}
		}
	}

	// Deterministic stop at the horizon: every node gets STOP at EndNs.
	for _, a := range s.Actors {
		_ = a.Step(node.StepIn{At: s.EndNs, Kind: node.KindStop})
		s.stats.Steps++
	}
	s.stats.EndTimeNs = s.EndNs
	return s.stats
}

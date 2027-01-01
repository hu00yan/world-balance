// Package node is the deterministic state machine that runs on each simulated
// host. It never reads wall time or the OS RNG: every timestamp comes from the
// shared logical clock in StepIn.At, every random draw from the seeded stream,
// and every outbound packet is handed back to the network scheduler.
package node

import (
	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
)

type Msg struct {
	Src     int    `json:"src"`
	Dst     int    `json:"dst"`
	ReqSeq  uint64 `json:"req_seq"`
	Pkt     uint64 `json:"pkt"`
	Kind    string `json:"kind"` // "REQ" | "ACK"
	Payload uint64 `json:"payload"`
}

type Wire struct {
	Dst     int    `json:"dst"`
	Pkt     uint64 `json:"pkt"`
	DelayNs int64  `json:"delay_ns"`
	Msg     Msg    `json:"msg"`
}

const (
	KindInit  = "init"
	KindTimer = "timer"
	KindMsg   = "msg"
	KindStop  = "stop"
)

type StepIn struct {
	At   int64
	Kind string
	Msg  *Msg
}

type StepOut struct {
	Wires   []Wire
	TimerAt int64
	Done    bool
}

type Config struct {
	Seed  uint64
	ID    int
	N     int
	EndNs int64
}

type Node struct {
	cfg    Config
	rng    *dkernel.Stream
	state  uint64
	reqSeq uint64
	pkt    uint64
	timer  int64
	done   bool
	trace  *dkernel.Trace
}

func New(cfg Config) *Node {
	return &Node{
		cfg:   cfg,
		rng:   dkernel.NewStream(cfg.Seed, cfg.ID, 0x11),
		state: dkernel.SplitMix64(cfg.Seed ^ uint64(cfg.ID)*0x9e3779b97f4a7c15),
		trace: dkernel.NewTrace(),
	}
}

// NetworkDelayNs / NetworkDrop are the shared deterministic link model, keyed
// on (seed, src, dst, packet number). Same key -> same delay/drop in every
// arm and every run.
func NetworkDelayNs(seed uint64, src, dst int, pkt uint64) int64 {
	r := dkernel.SplitMix64(seed*1000003 + uint64(src)*1009 + uint64(dst)*7919 + pkt)
	return 200_000 + int64(r%600_000) // 200..800 us
}

func NetworkDrop(seed uint64, src, dst int, pkt uint64) bool {
	r := dkernel.SplitMix64(seed*1000003 + uint64(src)*1009 + uint64(dst)*7919 + pkt + 0x9e3779b97f4a7c15)
	return r%5 == 0 // 20% loss, same fraction as the MULTI relay
}

func (n *Node) log(at int64, format string, args ...any) {
	prefix := formatTime(at, n.cfg.ID)
	n.trace.Add(prefix+format, args...)
}

func formatTime(at int64, id int) string {
	// at|<node>| as a fixed-width prefix keeps the trace grep-able and hashed.
	return itoa(at) + "|" + itoa(int64(id)) + "|"
}

func itoa(v int64) string {
	if v == 0 {
		return "0"
	}
	neg := v < 0
	if neg {
		v = -v
	}
	var b [24]byte
	i := len(b)
	for v > 0 {
		i--
		b[i] = byte('0' + v%10)
		v /= 10
	}
	if neg {
		i--
		b[i] = '-'
	}
	return string(b[i:])
}

func (n *Node) firstTimer(from int64) int64 {
	return from + 1_000_000 + int64(n.rng.Intn(200_000))
}

func (n *Node) Step(in StepIn) StepOut {
	n.log(in.At, "EV %s", in.Kind)
	switch in.Kind {
	case KindInit:
		n.log(in.At, "START seed=%d node=%d n=%d", n.cfg.Seed, n.cfg.ID, n.cfg.N)
		n.timer = n.firstTimer(in.At)
		return StepOut{TimerAt: n.timer}
	case KindStop:
		n.log(in.At, "STOP state=%016x", n.state)
		n.done = true
		return StepOut{Done: true}
	case KindTimer:
		if in.At >= n.cfg.EndNs {
			n.log(in.At, "END state=%016x", n.state)
			n.done = true
			return StepOut{Done: true}
		}
		// Deterministic local work: three seeded draws folded into state.
		for i := 0; i < 3; i++ {
			x := n.rng.Next()
			n.state = dkernel.SplitMix64(n.state ^ x)
			n.log(in.At, "RNG %016x state=%016x", x, n.state)
		}
		dst := (n.cfg.ID + 1) % n.cfg.N
		n.reqSeq++
		n.pkt++
		payload := dkernel.SplitMix64(n.state ^ n.reqSeq ^ uint64(n.cfg.ID))
		n.state = dkernel.SplitMix64(n.state ^ payload)
		msg := Msg{Src: n.cfg.ID, Dst: dst, ReqSeq: n.reqSeq, Pkt: n.pkt, Kind: "REQ", Payload: payload}
		n.log(in.At, "TX pkt=%d seq=%d dst=%d p=%016x state=%016x", n.pkt, n.reqSeq, dst, payload, n.state)
		w := Wire{Dst: dst, Pkt: n.pkt, DelayNs: NetworkDelayNs(n.cfg.Seed, n.cfg.ID, dst, n.pkt), Msg: msg}
		n.timer = n.firstTimer(in.At)
		return StepOut{Wires: []Wire{w}, TimerAt: n.timer}
	case KindMsg:
		if in.Msg == nil {
			return StepOut{}
		}
		m := *in.Msg
		n.log(in.At, "RX %s from=%d seq=%d pkt=%d p=%016x", m.Kind, m.Src, m.ReqSeq, m.Pkt, m.Payload)
		n.state = dkernel.SplitMix64(n.state ^ m.Payload ^ m.ReqSeq)
		if m.Kind == "REQ" {
			// Reply deterministically; 1 in 4 replies picks a fresh payload.
			n.pkt++
			payload := dkernel.SplitMix64(n.state ^ n.pkt)
			n.log(in.At, "ACK seq=%d pkt=%d p=%016x state=%016x", m.ReqSeq, n.pkt, payload, n.state)
			ack := Msg{Src: n.cfg.ID, Dst: m.Src, ReqSeq: m.ReqSeq, Pkt: n.pkt, Kind: "ACK", Payload: payload}
			w := Wire{Dst: m.Src, Pkt: n.pkt, DelayNs: NetworkDelayNs(n.cfg.Seed, n.cfg.ID, m.Src, n.pkt), Msg: ack}
			return StepOut{Wires: []Wire{w}}
		}
		n.log(in.At, "ACKED seq=%d state=%016x", m.ReqSeq, n.state)
		return StepOut{}
	}
	return StepOut{TimerAt: n.timer}
}

func (n *Node) Trace() *dkernel.Trace { return n.trace }

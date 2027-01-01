package main

import (
	"encoding/binary"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"net"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
	"github.com/hu00yan/world-balance/cluster/internal/node"
	"github.com/hu00yan/world-balance/cluster/internal/sim"
)

func readFrame(r io.Reader) ([]byte, error) {
	var hdr [4]byte
	if _, err := io.ReadFull(r, hdr[:]); err != nil {
		return nil, err
	}
	n := binary.BigEndian.Uint32(hdr[:])
	if n > 8<<20 {
		return nil, fmt.Errorf("frame too large: %d", n)
	}
	b := make([]byte, n)
	_, err := io.ReadFull(r, b)
	return b, err
}

func writeFrame(w io.Writer, b []byte) error {
	var hdr [4]byte
	binary.BigEndian.PutUint32(hdr[:], uint32(len(b)))
	if _, err := w.Write(hdr[:]); err != nil {
		return err
	}
	_, err := w.Write(b)
	return err
}

func writeJSON(w io.Writer, v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	return writeFrame(w, b)
}

func readJSON(r io.Reader, v any) error {
	b, err := readFrame(r)
	if err != nil {
		return err
	}
	return json.Unmarshal(b, v)
}

type localActor struct{ n *node.Node }

func (a localActor) Step(in node.StepIn) node.StepOut { return a.n.Step(in) }

type remoteActor struct{ conn net.Conn }

func (a remoteActor) Step(in node.StepIn) node.StepOut {
	if err := writeJSON(a.conn, in); err != nil {
		panic(fmt.Sprintf("lockstep write: %v", err))
	}
	var out node.StepOut
	if err := readJSON(a.conn, &out); err != nil {
		panic(fmt.Sprintf("lockstep read: %v", err))
	}
	return out
}

func hashLine(nodeID, events int, tr *dkernel.Trace) string {
	return fmt.Sprintf("node=%d events=%d fnv1a=%016x sha256=%s", nodeID, events, tr.FNV(), tr.SHA256())
}

func writeTrace(outDir string, id int, tr *dkernel.Trace) error {
	if outDir == "" {
		return nil
	}
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		return err
	}
	return os.WriteFile(filepath.Join(outDir, fmt.Sprintf("trace-node%d.txt", id)), []byte(tr.Text()), 0o644)
}

func commonFlags(fs *flag.FlagSet) (nodes *int, seed *uint64, endMs *int64, out *string) {
	nodes = fs.Int("nodes", 2, "number of simulated nodes")
	seed = fs.Uint64("seed", 7, "global seed (same seed -> same trace)")
	endMs = fs.Int64("end-ms", 100, "virtual time horizon in milliseconds")
	out = fs.String("out", "", "directory for per-node trace files")
	return
}

func main() {
	if len(os.Args) < 2 {
		fmt.Fprintln(os.Stderr, "usage: multid <sim|coord|node> [flags]")
		os.Exit(2)
	}
	mode := os.Args[1]
	fs := flag.NewFlagSet(mode, flag.ExitOnError)
	switch mode {
	case "sim":
		nodes, seed, endMs, out := commonFlags(fs)
		faultNode := fs.Int("fault-node", -1, "node whose outbound link is faulted (-1 = off)")
		faultPct := fs.Int("fault-pct", 100, "fault loss percentage during the window")
		faultFrom := fs.Int64("fault-from-ms", 0, "fault window start (ms)")
		faultTo := fs.Int64("fault-to-ms", 0, "fault window end (ms)")
		_ = fs.Parse(os.Args[2:])
		f := sim.Fault{Node: *faultNode, Pct: *faultPct, FromNs: *faultFrom * 1_000_000, ToNs: *faultTo * 1_000_000}
		runSim(*nodes, *seed, *endMs*1_000_000, *out, f)
	case "coord":
		nodes, seed, endMs, out := commonFlags(fs)
		sock := fs.String("sock", "", "unix socket path for node processes")
		_ = fs.Parse(os.Args[2:])
		runCoord(*nodes, *seed, *endMs*1_000_000, *sock, *out)
	case "node":
		nodes, seed, endMs, out := commonFlags(fs)
		id := fs.Int("id", -1, "node id")
		sock := fs.String("sock", "", "coordinator unix socket path")
		_ = fs.Parse(os.Args[2:])
		runNode(*id, *nodes, *seed, *endMs*1_000_000, *sock, *out)
	default:
		fmt.Fprintf(os.Stderr, "unknown mode %q\n", mode)
		os.Exit(2)
	}
}

func runSim(nnodes int, seed uint64, endNs int64, out string, fault sim.Fault) {
	t0 := time.Now()
	ns := make([]*node.Node, nnodes)
	actors := make([]sim.Actor, nnodes)
	for i := 0; i < nnodes; i++ {
		ns[i] = node.New(node.Config{Seed: seed, ID: i, N: nnodes, EndNs: endNs})
		actors[i] = localActor{n: ns[i]}
	}
	sched := sim.New(seed, nnodes, endNs, actors)
	sched.Fault = fault
	st := sched.Run()
	wall := time.Since(t0)
	fmt.Printf("SIM seed=%d nodes=%d end_ns=%d steps=%d sent=%d delivered=%d dropped=%d wall_ms=%.3f\n",
		seed, nnodes, endNs, st.Steps, st.Sent, st.Delivered, st.Dropped, float64(wall.Microseconds())/1000.0)
	for i, n := range ns {
		tr := n.Trace()
		if err := writeTrace(out, i, tr); err != nil {
			fmt.Fprintln(os.Stderr, "trace write:", err)
		}
		fmt.Printf("NODE_HASH arm=sim %s\n", hashLine(i, len(tr.Lines), tr))
	}
}

func runCoord(nnodes int, seed uint64, endNs int64, sockPath, out string) {
	if sockPath == "" {
		fmt.Fprintln(os.Stderr, "coord requires --sock")
		os.Exit(2)
	}
	_ = os.Remove(sockPath)
	ln, err := net.Listen("unix", sockPath)
	if err != nil {
		fmt.Fprintln(os.Stderr, "listen:", err)
		os.Exit(1)
	}
	defer ln.Close()

	conns := make([]net.Conn, nnodes)
	for i := 0; i < nnodes; i++ {
		c, err := ln.Accept()
		if err != nil {
			fmt.Fprintln(os.Stderr, "accept:", err)
			os.Exit(1)
		}
		var hello struct{ ID int }
		if err := readJSON(c, &hello); err != nil {
			fmt.Fprintln(os.Stderr, "hello:", err)
			os.Exit(1)
		}
		if hello.ID < 0 || hello.ID >= nnodes {
			fmt.Fprintf(os.Stderr, "bad node id %d\n", hello.ID)
			os.Exit(1)
		}
		conns[hello.ID] = c
		for k := 0; k < nnodes; k++ {
			if conns[k] == nil {
				break
			}
		}
	}
	actors := make([]sim.Actor, nnodes)
	for i := 0; i < nnodes; i++ {
		actors[i] = remoteActor{conn: conns[i]}
	}
	t0 := time.Now()
	sched := sim.New(seed, nnodes, endNs, actors)
	st := sched.Run()
	wall := time.Since(t0)
	fmt.Printf("COORD seed=%d nodes=%d end_ns=%d steps=%d sent=%d delivered=%d dropped=%d wall_ms=%.3f\n",
		seed, nnodes, endNs, st.Steps, st.Sent, st.Delivered, st.Dropped, float64(wall.Microseconds())/1000.0)
	for _, c := range conns {
		_ = c.Close()
	}
}

func runNode(id, nnodes int, seed uint64, endNs int64, sockPath, out string) {
	if id < 0 || sockPath == "" {
		fmt.Fprintln(os.Stderr, "node requires --id and --sock")
		os.Exit(2)
	}
	c, err := net.Dial("unix", sockPath)
	if err != nil {
		fmt.Fprintln(os.Stderr, "dial:", err)
		os.Exit(1)
	}
	if err := writeJSON(c, struct{ ID int }{ID: id}); err != nil {
		fmt.Fprintln(os.Stderr, "hello:", err)
		os.Exit(1)
	}
	n := node.New(node.Config{Seed: seed, ID: id, N: nnodes, EndNs: endNs})
	for {
		var in node.StepIn
		if err := readJSON(c, &in); err != nil {
			// Coordinator closed after STOP.
			break
		}
		out := n.Step(in)
		if err := writeJSON(c, out); err != nil {
			fmt.Fprintln(os.Stderr, "step write:", err)
			os.Exit(1)
		}
		if in.Kind == node.KindStop {
			break
		}
	}
	_ = c.Close()
	tr := n.Trace()
	if err := writeTrace(out, id, tr); err != nil {
		fmt.Fprintln(os.Stderr, "trace write:", err)
	}
	fmt.Printf("NODE_HASH arm=lockstep %s\n", hashLine(id, len(tr.Lines), tr))
	_ = strings.TrimSpace
}

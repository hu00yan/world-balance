//go:build linux && amd64

// guestd is the /init workload for the QEMU arm. It is the same deterministic
// node state machine as internal/node, but its timestamps come from the shared
// logical clock supplied by the coordinator over /dev/ttyS1 (a QEMU chardev
// socket). It reads the guest's own icount-backed CLOCK_MONOTONIC and spins
// until the shared deadline is reached before executing each step.
package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"runtime"
	"runtime/debug"
	"strings"
	"syscall"
	"unsafe"

	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
	"github.com/hu00yan/world-balance/cluster/internal/node"
)

type cmd struct {
	Cmd   string    `json:"cmd"`
	At    int64     `json:"at"`
	Kind  string    `json:"kind,omitempty"`
	Seed  uint64    `json:"seed,omitempty"`
	ID    int       `json:"id,omitempty"`
	N     int       `json:"n,omitempty"`
	EndNs int64     `json:"end,omitempty"`
	Msg   *node.Msg `json:"msg,omitempty"`
}

type msgOut struct {
	Type    string      `json:"type"`
	At      int64       `json:"at"`
	Wires   []node.Wire `json:"wires,omitempty"`
	TimerAt int64       `json:"timer_at,omitempty"`
	Done    bool        `json:"done,omitempty"`
	Logs    []string    `json:"logs,omitempty"`
	Vct     int64       `json:"vct,omitempty"`
	Events  int         `json:"events,omitempty"`
	FNV     string      `json:"fnv,omitempty"`
	SHA     string      `json:"sha,omitempty"`
}

func clockNow() int64 {
	var ts syscall.Timespec
	_, _, _ = syscall.Syscall(syscall.SYS_CLOCK_GETTIME, 1, uintptr(unsafe.Pointer(&ts)), 0)
	return ts.Nsec + ts.Sec*1_000_000_000
}

func main() {
	runtime.GOMAXPROCS(1)
	debug.SetGCPercent(-1)
	_ = os.MkdirAll("/proc", 0555)
	_ = os.MkdirAll("/sys", 0555)
	_ = os.MkdirAll("/dev", 0755)
	_ = syscall.Mount("proc", "/proc", "proc", 0, "")
	_ = syscall.Mount("sysfs", "/sys", "sysfs", 0, "")
	_ = syscall.Mount("devtmpfs", "/dev", "devtmpfs", 0, "")

	// /dev/ttyS1 is the second ISA serial port: QEMU chardev socket to the
	// coordinator. ttyS0 is the kernel console (logs only).
	f, err := os.OpenFile("/dev/ttyS1", os.O_RDWR, 0)
	if err != nil {
		fmt.Printf("GUEST_ERR ttyS1: %v\n", err)
		poweroff()
	}
	r := bufio.NewReaderSize(f, 1<<16)
	w := bufio.NewWriterSize(f, 1<<16)
	enc := json.NewEncoder(w)

	send := func(m any) {
		_ = enc.Encode(m)
		_ = w.Flush()
	}

	var nd *node.Node
	var base int64
	var sentLogs int

	// announce ourselves
	send(map[string]any{"type": "hello", "id": -1})

	for {
		line, err := r.ReadString('\n')
		if err != nil {
			break
		}
		line = strings.TrimSpace(line)
		if line == "" {
			continue
		}
		var c cmd
		if err := json.Unmarshal([]byte(line), &c); err != nil {
			continue
		}
		switch c.Cmd {
		case "init":
			base = clockNow()
			nd = node.New(node.Config{Seed: c.Seed, ID: c.ID, N: c.N, EndNs: c.EndNs})
			out := nd.Step(node.StepIn{At: 0, Kind: node.KindInit})
			sentLogs = len(nd.Trace().Lines)
			send(msgOut{Type: "out", At: 0, Wires: out.Wires, TimerAt: out.TimerAt, Logs: nd.Trace().Lines[:sentLogs], Vct: clockNow() - base})
		case "step":
			// Shared logical deadline: spin on the guest's icount-backed
			// clock until our local virtual time reaches the coordinator's
			// global timestamp.
			for clockNow()-base < c.At {
			}
			in := node.StepIn{At: c.At, Kind: c.Kind, Msg: c.Msg}
			out := nd.Step(in)
			all := nd.Trace().Lines
			logs := append([]string(nil), all[sentLogs:]...)
			sentLogs = len(all)
			send(msgOut{Type: "out", At: c.At, Wires: out.Wires, TimerAt: out.TimerAt, Done: out.Done, Logs: logs, Vct: clockNow() - base})
		case "stop", "finish":
			if nd != nil {
				out := nd.Step(node.StepIn{At: c.At, Kind: node.KindStop})
				all := nd.Trace().Lines
				logs := append([]string(nil), all[sentLogs:]...)
				sentLogs = len(all)
				tr := nd.Trace()
				send(msgOut{Type: "out", At: c.At, Done: true, Logs: logs, Vct: clockNow() - base})
				_ = out
				send(msgOut{Type: "hash", Events: len(all), FNV: fmt.Sprintf("%016x", tr.FNV()), SHA: tr.SHA256()})
			}
			_ = w.Flush()
			if c.Cmd == "stop" {
				poweroff()
			}
		}
	}
	_ = dkernel.FNVOffset
	poweroff()
}

func poweroff() {
	_ = syscall.Reboot(syscall.LINUX_REBOOT_CMD_POWER_OFF)
	select {}
}

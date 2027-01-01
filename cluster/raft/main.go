// raftkv: an unmodified hashicorp/raft 2-node KV cluster, run as /init in QEMU.
package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"io"
	"net"
	"os"
	"runtime"
	"strconv"
	"sort"
	"strings"
	"sync"
	"syscall"
	"time"
	"unsafe"

	"github.com/hashicorp/raft"
)

func splitmix64(x uint64) uint64 {
	x += 0x9e3779b97f4a7c15
	z := x
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

func fnvAdd(h uint64, s string) uint64 {
	for i := 0; i < len(s); i++ {
		h ^= uint64(s[i])
		h *= 0x100000001b3
	}
	h ^= '\n'
	h *= 0x100000001b3
	return h
}

func clockNow() int64 {
	var ts syscall.Timespec
	_, _, _ = syscall.Syscall(228, 1, uintptr(unsafe.Pointer(&ts)), 0)
	return ts.Nsec + ts.Sec*1_000_000_000
}

func ev(tag string, format string, args ...any) {
	fmt.Printf("TRACE vt=%d id=%s event=%s %s\n", clockNow(), tag, format, fmt.Sprintf("", args...))
}

var faultDecision = make(chan bool, 1)

type FSM struct {
	mu       sync.Mutex
	store    map[string]string
	applied  int
	setCount int
	cmdHash  uint64
	logHash  uint64
	logs     []string
	id       int
	nops     int
	printed  bool
}

func newFSM(id, nops int) *FSM {
	return &FSM{store: map[string]string{}, cmdHash: 0xcbf29ce484222325, logHash: 0xcbf29ce484222325, id: id, nops: nops}
}

func (f *FSM) Apply(l *raft.Log) interface{} {
	f.mu.Lock()
	defer f.mu.Unlock()
	cmd := strings.TrimSpace(string(l.Data))
	fields := strings.Fields(cmd)
	if len(fields) == 3 && fields[0] == "set" {
		f.store[fields[1]] = fields[2]
		f.setCount++
		recCmd := fmt.Sprintf("%d|%s", l.Index, cmd)
		recLog := fmt.Sprintf("%d|%d|%s", l.Index, l.Term, cmd)
		f.cmdHash = fnvAdd(f.cmdHash, recCmd)
		f.logHash = fnvAdd(f.logHash, recLog)
		f.logs = append(f.logs, recLog)
		fmt.Printf("TRACE vt=%d event=APPLY idx=%d term=%d cmd=%q\n", clockNow(), l.Index, l.Term, cmd)
		if f.setCount == f.nops && !f.printed {
			f.printed = true
			fmt.Printf("RAFT_RESULT id=%d n=%d sets=%d applied=%d cmd_hash=%016x log_hash=%016x state_hash=%016x\n",
				f.id, f.nops, f.setCount, f.applied+1, f.cmdHash, f.logHash, stateHash(f.store))
		}
	}
	f.applied++
	return nil
}

func (f *FSM) Snapshot() (raft.FSMSnapshot, error) { return &snap{}, nil }

func (f *FSM) Restore(rc io.ReadCloser) error { _ = rc.Close(); return nil }

type snap struct{}

func (s *snap) Persist(sink raft.SnapshotSink) error { _ = sink.Cancel(); return nil }
func (s *snap) Release()                              {}

func setupNet(ip string) {
	// eth0 up + address, copied from the MULTI guest bootstrap.
	fd, err := syscall.Socket(syscall.AF_INET, syscall.SOCK_DGRAM, 0)
	if err != nil {
		fmt.Println("NET_ERR socket", err)
		return
	}
	defer syscall.Close(fd)
	copy4 := func(v uint64) [4]byte {
		return [4]byte{byte(v >> 24), byte(v >> 16), byte(v >> 8), byte(v)}
	}
	var ifr struct {
		Name [16]byte
		Addr struct {
			Family uint16
			Port   uint16
			Addr   [4]byte
			Zero   [8]byte
		}
		Pad [8]byte
	}
	copy(ifr.Name[:], "eth0")
	var parts [4]uint64
	fmt.Sscanf(ip, "%d.%d.%d.%d", &parts[0], &parts[1], &parts[2], &parts[3])
	var b4 [4]byte
	for i := 0; i < 4; i++ {
		b4[i] = byte(parts[i])
	}
	ifr.Addr.Family = syscall.AF_INET
	ifr.Addr.Addr = b4
	if _, _, e := syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8916, uintptr(unsafe.Pointer(&ifr))); e != 0 {
		fmt.Println("NET_ERR addr", e)
	}
	// flags up
	var iff struct {
		Name  [16]byte
		Flags uint16
		Pad   [22]byte
	}
	copy(iff.Name[:], "eth0")
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8913, uintptr(unsafe.Pointer(&iff)))
	iff.Flags |= 1
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8914, uintptr(unsafe.Pointer(&iff)))
	_ = copy4
	fmt.Printf("NET_READY ip=%s\n", ip)
}

func loadModules() {
	dir := "/lib/modules/6.6.134-0-virt"
	mods := []string{"failover", "net_failover", "virtio_net"}
	for _, m := range mods {
		path := dir + "/" + m + ".ko"
		fd, err := syscall.Open(path, syscall.O_RDONLY|syscall.O_CLOEXEC, 0)
		if err != nil {
			fmt.Printf("MODERR open %s: %v\n", path, err)
			continue
		}
		_, _, e := syscall.Syscall(313, uintptr(fd), uintptr(unsafe.Pointer(&[]byte{0}[0])), 0)
		if e != 0 {
			fmt.Printf("MODERR finit %s: %v\n", path, e)
		}
		syscall.Close(fd)
	}
}

func mountAll() {
	_ = os.MkdirAll("/proc", 0555)
	_ = os.MkdirAll("/sys", 0555)
	_ = os.MkdirAll("/dev", 0755)
	_ = syscall.Mount("proc", "/proc", "proc", 0, "")
	_ = syscall.Mount("sysfs", "/sys", "sysfs", 0, "")
	_ = syscall.Mount("devtmpfs", "/dev", "devtmpfs", 0, "")
}

func cmdline() map[string]string {
	b, _ := os.ReadFile("/proc/cmdline")
	m := map[string]string{}
	for _, f := range strings.Fields(string(b)) {
		if i := strings.IndexByte(f, '='); i > 0 {
			m[f[:i]] = f[i+1:]
		}
	}
	return m
}

func stateHash(store map[string]string) uint64 {
	keys := make([]string, 0, len(store))
	for k := range store {
		keys = append(keys, k)
	}
	sort.Strings(keys)
	h := uint64(0xcbf29ce484222325)
	for _, k := range keys {
		h = fnvAdd(h, k+"="+store[k])
	}
	return h
}


func governor(id int) {
	f, err := os.OpenFile("/dev/ttyS1", os.O_RDWR, 0)
	if err != nil {
		fmt.Printf("GOV_ERR open ttyS1: %v\n", err)
		return
	}
	rd := bufio.NewReaderSize(f, 1<<16)
	wr := bufio.NewWriterSize(f, 1<<16)
	send := func(v any) {
		b, _ := json.Marshal(v)
		wr.Write(b)
		wr.WriteByte('\n')
		wr.Flush()
	}
	base := clockNow()
	send(map[string]any{"type": "hello", "id": id, "base": base})
	for {
		line, err := rd.ReadString('\n')
		if err != nil {
			return
		}
		var c struct {
			Cmd    string `json:"cmd"`
			Target int64  `json:"target"`
			Crash  *bool  `json:"crash"`
		}
		if json.Unmarshal([]byte(line), &c) != nil {
			continue
		}
		if c.Cmd == "fault" && c.Crash != nil {
			select {
			case faultDecision <- *c.Crash:
			default:
			}
			continue
		}
		if c.Cmd == "sync" {
			base = clockNow()
			send(map[string]any{"type": "sync", "id": id, "base": base})
			continue
		}
		if c.Cmd != "runto" {
			continue
		}
		for clockNow() < c.Target {
			runtime.Gosched()
		}
		send(map[string]any{"type": "done", "id": id, "at": clockNow() - base})
	}
}

func main() {
	mountAll()
	loadModules()
	cl := cmdline()
	ip := strings.TrimSpace(cl["ip"])
	id := 0
	if s := cl["id"]; s != "" {
		id, _ = strconv.Atoi(s)
	}
	nodes := 2
	if s := cl["nodes"]; s != "" {
		nodes, _ = strconv.Atoi(s)
	}
	if ip == "" {
		ip = fmt.Sprintf("10.0.0.%d", id+1)
	}
	seed := uint64(7)
	fmt.Sscanf(cl["seed"], "%d", &seed)
	nops := 20
	fmt.Sscanf(cl["n"], "%d", &nops)
	faultK := 0
	if s := cl["fault_k"]; s != "" {
		faultK, _ = strconv.Atoi(s)
	}
	branch := cl["branch"] == "1"
	port := "9000"
	if p := cl["port"]; p != "" {
		port = p
	}
	setupNet(ip)
	addr := net.JoinHostPort(ip, port)
	fmt.Printf("RAFT_START id=%d nodes=%d seed=%d n=%d ip=%s\n", id, nodes, seed, nops, ip)
	if cl["gov"] == "1" {
		go governor(id)
	}

	fsm := newFSM(id, nops)
	logStore := raft.NewInmemStore()
	stableStore := raft.NewInmemStore()
	snaps := raft.NewInmemSnapshotStore()
	cfg := raft.DefaultConfig()
	cfg.LocalID = raft.ServerID(fmt.Sprintf("node%d", id))
	cfg.SnapshotThreshold = 1 << 30
	cfg.SnapshotInterval = time.Hour
	cfg.LogOutput = io.Discard
	trans, err := raft.NewTCPTransport(addr, nil, 3, 60*time.Second, io.Discard)
	if err != nil {
		fmt.Printf("ERRLIB transport: %v\n", err)
		poweroff()
	}
	r, err := raft.NewRaft(cfg, fsm, logStore, stableStore, snaps, trans)
	if err != nil {
		fmt.Printf("ERRLIB raft: %v\n", err)
		poweroff()
	}
	if id == 0 {
		servers := make([]raft.Server, 0, nodes)
		for i := 0; i < nodes; i++ {
			servers = append(servers, raft.Server{
				ID:      raft.ServerID(fmt.Sprintf("node%d", i)),
				Address: raft.ServerAddress(net.JoinHostPort(fmt.Sprintf("10.0.0.%d", i+1), port)),
			})
		}
		f := r.BootstrapCluster(raft.Configuration{Servers: servers})
		fmt.Printf("BOOTSTRAP err=%v\n", f.Error())
	}
	fmt.Printf("RAFT_READY id=%d\n", id)

	go func() {
		leaderPrinted := false
		faultPrinted := false
		for {
			fsm.mu.Lock()
			sets := fsm.setCount
			fsm.mu.Unlock()
			if sets >= nops {
				return
			}
			if r.State() == raft.Leader {
				if !leaderPrinted {
					leaderPrinted = true
					fmt.Printf("RAFT_LEADER id=%d vt=%d\n", id, clockNow())
				}
				i := -1
				fsm.mu.Lock()
				for k := 0; k < nops; k++ {
					if _, ok := fsm.store[fmt.Sprintf("k%d", k)]; !ok {
						i = k
						break
					}
				}
				fsm.mu.Unlock()
				if i < 0 {
					return
				}
				val := splitmix64(seed*1000003 + uint64(i))
				cmd := fmt.Sprintf("set k%d %d", i, val)
				f := r.Apply([]byte(cmd), 30*time.Second)
				if err := f.Error(); err != nil {
					time.Sleep(20 * time.Millisecond)
					continue
				}
				fsm.mu.Lock()
				s2 := fsm.setCount
				fsm.mu.Unlock()
				if faultK > 0 && !faultPrinted && id == 0 && s2 >= faultK {
					faultPrinted = true
					fmt.Printf("FAULT_READY id=%d setCount=%d vt=%d\n", id, s2, clockNow())
					if branch {
						crash := <-faultDecision
						if !crash {
							fmt.Printf("FAULT_SKIP id=%d\n", id)
							continue
						}
					}
					_ = r.Shutdown().Error()
					fmt.Printf("FAULT_SHUTDOWN id=%d\n", id)
					select {}
				}
				continue
			}
			time.Sleep(20 * time.Millisecond)
		}
	}()

	// Wait until this node has applied all nops set commands.
	deadline := time.Now().Add(3000 * time.Second)
	for {
		fsm.mu.Lock()
		sets := fsm.setCount
		applied := fsm.applied
		ch := fsm.cmdHash
		lh := fsm.logHash
		sh := stateHash(fsm.store)
		fsm.mu.Unlock()
		if sets >= nops || time.Now().After(deadline) {
			fmt.Printf("RAFT_RESULT id=%d n=%d sets=%d applied=%d cmd_hash=%016x log_hash=%016x state_hash=%016x\n",
				id, nops, sets, applied, ch, lh, sh)
			break
		}
		time.Sleep(20 * time.Millisecond)
	}
	// Give the peer a moment to finish applying before we power off.
	time.Sleep(10 * time.Second)
	_ = r.Shutdown().Error()
	if cl["gov"] == "1" {
		select {}
	}
	poweroff()
}

func poweroff() {
	_ = syscall.Reboot(syscall.LINUX_REBOOT_CMD_POWER_OFF)
	select {}
}

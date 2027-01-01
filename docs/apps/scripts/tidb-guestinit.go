// tidbguest: /init for a shared-clock gated QEMU guest that runs one TiDB
// component (pd / tikv / tidb) or the SQL client, and gates time via /dev/ttyS1.
package main

import (
	"bufio"
	"encoding/json"
	"fmt"
	"os"
	"net"
	"os/exec"
	"runtime"
	"strconv"
	"strings"
	"syscall"
	"time"
	"unsafe"
)

func clockNow() int64 {
	var ts syscall.Timespec
	_, _, _ = syscall.Syscall(228, 1, uintptr(unsafe.Pointer(&ts)), 0)
	return ts.Nsec + ts.Sec*1_000_000_000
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

func mountAll() {
	_ = os.MkdirAll("/proc", 0555)
	_ = os.MkdirAll("/sys", 0555)
	_ = os.MkdirAll("/dev", 0755)
	_ = os.MkdirAll("/data", 0755)
	_ = os.MkdirAll("/tmp", 0777)
	_ = syscall.Mount("proc", "/proc", "proc", 0, "")
	_ = syscall.Mount("sysfs", "/sys", "sysfs", 0, "")
	_ = syscall.Mount("devtmpfs", "/dev", "devtmpfs", 0, "")
	_ = syscall.Mount("tmpfs", "/data", "tmpfs", 0, "size=6144m")
	_ = syscall.Mount("tmpfs", "/tmp", "tmpfs", 0, "size=512m")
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

func setupNet(ip string) {
	fd, err := syscall.Socket(syscall.AF_INET, syscall.SOCK_DGRAM, 0)
	if err != nil {
		fmt.Println("NET_ERR socket", err)
		return
	}
	defer syscall.Close(fd)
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
	var iff struct {
		Name  [16]byte
		Flags uint16
		Pad   [22]byte
	}
	copy(iff.Name[:], "eth0")
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8913, uintptr(unsafe.Pointer(&iff)))
	iff.Flags |= 1
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8914, uintptr(unsafe.Pointer(&iff)))
	var lof struct {
		Name  [16]byte
		Flags uint16
		Pad   [22]byte
	}
	copy(lof.Name[:], "lo")
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8913, uintptr(unsafe.Pointer(&lof)))
	lof.Flags |= 1
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8914, uintptr(unsafe.Pointer(&lof)))
	var ifq struct {
		Name [16]byte
		Addr struct {
			Family uint16
			Port   uint16
			Addr   [4]byte
			Zero   [8]byte
		}
		Pad [8]byte
	}
	copy(ifq.Name[:], "eth0")
	syscall.Syscall(syscall.SYS_IOCTL, uintptr(fd), 0x8915, uintptr(unsafe.Pointer(&ifq)))
	fmt.Printf("NET_READY ip=%s readback=%d.%d.%d.%d\n", ip, ifq.Addr.Addr[0], ifq.Addr.Addr[1], ifq.Addr.Addr[2], ifq.Addr.Addr[3])
}

func waitTCP(addr string) {
	for i := 0; i < 200000; i++ {
		c, err := net.DialTimeout("tcp", addr, 200*time.Millisecond)
		if err == nil {
			c.Close()
			return
		}
		time.Sleep(100 * time.Millisecond)
	}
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
	freeze := false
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
			Freeze bool   `json:"freeze"`
		}
		if json.Unmarshal([]byte(line), &c) != nil {
			continue
		}
		if c.Cmd == "sync" {
			base = clockNow()
			send(map[string]any{"type": "sync", "id": id, "base": base})
			continue
		}
		if c.Cmd == "freeze" {
			freeze = c.Freeze
			send(map[string]any{"type": "frozen", "id": id, "frozen": freeze})
			continue
		}
		if c.Cmd != "runto" {
			continue
		}
		if !freeze {
			for clockNow() < c.Target {
				runtime.Gosched()
				time.Sleep(0)
			}
		}
		send(map[string]any{"type": "done", "id": id, "at": clockNow() - base})
	}
}

func main() {
	mountAll()
	loadModules()
	cl := cmdline()
	role := cl["role"]
	id, _ := strconv.Atoi(cl["id"])
	ip := cl["ip"]
	if ip == "" {
		ip = fmt.Sprintf("10.0.0.%d", id+1)
	}
	setupNet(ip)
	fmt.Printf("GUEST_START role=%s id=%d ip=%s\n", role, id, ip)
	go governor(id)

	var bin string
	var args []string
	switch role {
	case "pd":
		bin = "/pd-server"
		args = []string{"--name=pd-0", "--data-dir=/data/pd",
			"--client-urls=http://0.0.0.0:2379", "--advertise-client-urls=http://" + ip + ":2379",
			"--peer-urls=http://0.0.0.0:2380", "--advertise-peer-urls=http://" + ip + ":2380",
			"--initial-cluster=pd-0=http://" + ip + ":2380", "--log-level=warn", "--log-file="}
	case "tikv":
		waitTCP("10.0.0.1:2379")
		bin = "/tikv-server"
		args = []string{"--pd-endpoints=10.0.0.1:2379", "--addr=" + ip + ":20160", "--advertise-addr=" + ip + ":20160",
			"--status-addr=" + ip + ":20180", "--data-dir=/data/tikv", "--log-level=warn"}
	case "tidb":
		waitTCP("10.0.0.1:2379")
		bin = "/tidb-server"
		args = []string{"-store=tikv", "-path=10.0.0.1:2379", "-status=10080",
			"-advertise-address=" + ip, "-P", "4000", "-host=0.0.0.0", "-lease=0"}
	case "client":
		go func() {
			for round := 0; round < 8; round++ {
				if round == 0 {
					time.Sleep(1 * time.Second)
				} else {
					time.Sleep(10 * time.Second)
				}
				for _, a := range []string{"10.0.0.1:2379", "10.0.0.2:20160", "10.0.0.3:4000"} {
					c, err := net.DialTimeout("tcp", a, 500*time.Millisecond)
					if err != nil {
						fmt.Printf("DIAG round=%d dial %s ERR %v\n", round, a, err)
					} else {
						c.Close()
						fmt.Printf("DIAG round=%d dial %s OK\n", round, a)
					}
				}
			}
		}()
		bin = "/wbsql"
		args = []string{"root@tcp(10.0.0.3:4000)/?timeout=2s&readTimeout=60s&writeTimeout=60s", "7"}
	default:
		fmt.Printf("UNKNOWN role %s\n", role)
		for {
			time.Sleep(time.Hour)
		}
	}
	fmt.Printf("COMPONENT_START role=%s bin=%s\n", role, bin)
	runOnce := func() {
		cmd := exec.Command(bin, args...)
		cmd.Stdout = os.Stdout
		cmd.Stderr = os.Stdout
		cmd.Env = append(os.Environ(), "TZ=UTC", "HOME=/tmp")
		if err := cmd.Start(); err != nil {
			fmt.Printf("COMPONENT_ERR %v\n", err)
			return
		}
		err := cmd.Wait()
		fmt.Printf("COMPONENT_EXIT role=%s err=%v\n", role, err)
	}
	if role == "tikv" || role == "tidb" {
		go func() {
			for i := 0; i < 8; i++ {
				runOnce()
				fmt.Printf("COMPONENT_RESTART role=%s n=%d\n", role, i+1)
				time.Sleep(time.Second)
			}
		}()
	} else {
		go runOnce()
	}
	for {
		time.Sleep(time.Hour)
	}
}

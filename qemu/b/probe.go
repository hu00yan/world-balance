package main

import (
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"os"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"
	"unsafe"
)

//go:noescape
func rdtsc() uint64

type timespec struct{ Sec, Nsec int64 }

func clockGettime(clock int32) (int64, int64) {
	var ts timespec
	syscall.Syscall(228, uintptr(clock), uintptr(unsafe.Pointer(&ts)), 0)
	return ts.Sec, ts.Nsec
}

func getrandom(n int) []byte {
	b := make([]byte, n)
	syscall.Syscall(318, uintptr(unsafe.Pointer(&b[0])), uintptr(n), 0)
	return b
}

func mixU64(h interface{ Write([]byte) (int, error) }, v uint64) {
	var b [8]byte
	for i := 0; i < 8; i++ {
		b[i] = byte(v >> (8 * i))
	}
	h.Write(b[:])
}

func mixStr(h interface{ Write([]byte) (int, error) }, s string) {
	h.Write([]byte(s))
}

var counter int64

func worker(id int, wg *sync.WaitGroup, sums *[4][32]byte) {
	defer wg.Done()
	h := sha256.New()
	mixStr(h, fmt.Sprintf("worker-%d", id))
	var lops int64
	var lmu sync.Mutex
	for j := 0; j < 20000; j++ {
		atomic.AddInt64(&counter, 1)
		lops++
		if j%2000 == 0 {
			s, ns := clockGettime(1)
			mixU64(h, uint64(s))
			mixU64(h, uint64(ns))
			mixU64(h, rdtsc())
			lmu.Lock()
			lmu.Unlock()
		}
		if j%5000 == 0 {
			time.Sleep(100 * time.Microsecond)
		}
	}
	mixU64(h, uint64(lops))
	copy(sums[id][:], h.Sum(nil))
}

func main() {
	_ = os.MkdirAll("/proc", 0755)
	_ = syscall.Mount("proc", "/proc", "proc", 0, "")
	out := os.Stdout
	fmt.Fprintln(out, "PROBE_START")
	ms0, ns0 := clockGettime(1)
	rs0, rns0 := clockGettime(0)
	t0 := rdtsc()
	rnd := getrandom(32)
	fmt.Fprintf(out, "mono0=%d.%09d\n", ms0, ns0)
	fmt.Fprintf(out, "real0=%d.%09d\n", rs0, rns0)
	fmt.Fprintf(out, "rdtsc0=%d\n", t0)
	fmt.Fprintf(out, "random=%s\n", hex.EncodeToString(rnd))

	start := time.Now()
	var wg sync.WaitGroup
	var sums [4][32]byte
	for i := 0; i < 4; i++ {
		wg.Add(1)
		go worker(i, &wg, &sums)
	}
	wg.Wait()
	elapsed := time.Since(start)

	ms1, ns1 := clockGettime(1)
	rs1, rns1 := clockGettime(0)
	t1 := rdtsc()
	fmt.Fprintf(out, "mono1=%d.%09d\n", ms1, ns1)
	fmt.Fprintf(out, "real1=%d.%09d\n", rs1, rns1)
	fmt.Fprintf(out, "rdtsc1=%d\n", t1)
	fmt.Fprintf(out, "elapsed=%d\n", elapsed.Nanoseconds())
	fmt.Fprintf(out, "counter=%d\n", atomic.LoadInt64(&counter))

	H := sha256.New()
	for i := 0; i < 4; i++ {
		H.Write(sums[i][:])
	}
	mixU64(H, uint64(ms0))
	mixU64(H, uint64(ns0))
	mixU64(H, uint64(rs0))
	mixU64(H, uint64(rns0))
	mixU64(H, t0)
	H.Write(rnd)
	mixU64(H, uint64(ms1))
	mixU64(H, uint64(ns1))
	mixU64(H, uint64(rs1))
	mixU64(H, uint64(rns1))
	mixU64(H, t1)
	fmt.Fprintf(out, "H=%s\n", hex.EncodeToString(H.Sum(nil)))
	fmt.Fprintln(out, "PROBE_END")

	if os.Getpid() != 1 {
		return
	}
	if b, err := os.ReadFile("/proc/cmdline"); err == nil && strings.Contains(string(b), "detsim_forever") {
		for {
			time.Sleep(time.Hour)
		}
	}
	// poweroff this VM (PID 1); QEMU exits on ACPI powerdown
	syscall.Reboot(0x4321fedc)
	select {}
}

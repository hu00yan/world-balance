package main

import (
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"os"
	"runtime"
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

const N = 20000

var (
	counter int64
	idx     int64
	order   = make([]byte, 2*N)
	start   int64
	ready   int64
)

func pin(cpu int) {
	var mask [128]byte
	mask[cpu/8] = 1 << (uint(cpu) % 8)
	syscall.Syscall(203, 0, 128, uintptr(unsafe.Pointer(&mask[0])))
}

func worker(id int, samples *[2][8]uint64, wg *sync.WaitGroup) {
	defer wg.Done()
	runtime.LockOSThread()
	pin(id)
	atomic.AddInt64(&ready, 1)
	for atomic.LoadInt64(&start) == 0 {
	}
	ns := 0
	for j := 0; j < N; j++ {
		atomic.AddInt64(&counter, 1)
		pos := atomic.AddInt64(&idx, 1) - 1
		order[pos] = byte(id)
		if j%2500 == 0 && ns < 8 {
			s, n := clockGettime(1)
			samples[id][ns] = uint64(s)*1000000000 + uint64(n)
			ns++
		}
		if j == N/2 {
			time.Sleep(200 * time.Microsecond)
		}
	}
}

func main() {
	runtime.GOMAXPROCS(2)
	fmt.Fprintln(os.Stdout, "SMP_PROBE_START")
	var wg sync.WaitGroup
	var samples [2][8]uint64
	for i := 0; i < 2; i++ {
		wg.Add(1)
		go worker(i, &samples, &wg)
	}
	for atomic.LoadInt64(&ready) < 2 {
	}
	atomic.StoreInt64(&start, 1)
	wg.Wait()

	// run-length summary of the interleaving and first switch points
	runs := 1
	first := []int{}
	last := -1
	counts := [2]int{}
	runLen := 0
	maxRun := 0
	for i := 0; i < 2*N; i++ {
		v := int(order[i])
		counts[v]++
		if v != last {
			if last != -1 {
				if runLen > maxRun {
					maxRun = runLen
				}
				runs++
				if len(first) < 12 {
					first = append(first, i)
				}
			}
			last = v
			runLen = 0
		}
		runLen++
	}
	if runLen > maxRun {
		maxRun = runLen
	}

	h := sha256.New()
	h.Write(order)
	for i := 0; i < 2; i++ {
		for j := 0; j < 8; j++ {
			var b [8]byte
			v := samples[i][j]
			for k := 0; k < 8; k++ {
				b[k] = byte(v >> (8 * k))
			}
			h.Write(b[:])
		}
	}
	sum := h.Sum(nil)
	fmt.Fprintf(os.Stdout, "H=%s\n", hex.EncodeToString(sum))
	fmt.Fprintf(os.Stdout, "counter=%d runs=%d maxrun=%d counts=%d,%d\n", atomic.LoadInt64(&counter), runs, maxRun, counts[0], counts[1])
	fmt.Fprintf(os.Stdout, "first_switches=%v\n", first)
	head := ""
	for i := 0; i < 64; i++ {
		if order[i] == 0 {
			head += "0"
		} else {
			head += "1"
		}
	}
	fmt.Fprintf(os.Stdout, "head=%s\n", head)
	fmt.Fprintln(os.Stdout, "SMP_PROBE_END")
	syscall.Reboot(0x4321fedc)
}

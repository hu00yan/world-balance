// Control arm: two independent processes, real UDP loopback, host wall clock
// (time.Now) in every trace line. Same seed and same protocol as the
// deterministic arms, but no shared logical clock. Mirrors the MULTI QEMU
// failure where each side timestamps with its own drifting clock.
package main

import (
	"flag"
	"fmt"
	"net"
	"os"
	"strconv"
	"time"

	"github.com/hu00yan/world-balance/cluster/internal/dkernel"
)

func main() {
	mode := flag.String("mode", "", "client|server")
	port := flag.Int("port", 17001, "udp port")
	seed := flag.Uint64("seed", 7, "seed")
	n := flag.Int("n", 100, "requests")
	flag.Parse()

	tr := dkernel.NewTrace()
	rng := dkernel.NewStream(*seed, 0, 0x99)

	if *mode == "server" {
		pc, err := net.ListenPacket("udp4", fmt.Sprintf("127.0.0.1:%d", *port))
		if err != nil {
			fmt.Fprintln(os.Stderr, "listen:", err)
			os.Exit(1)
		}
		buf := make([]byte, 256)
		got := 0
		for {
			nr, addr, err := pc.ReadFrom(buf)
			if err != nil {
				continue
			}
			mono := time.Now().UnixNano()
			msg := string(buf[:nr])
			tr.Add("%d|server|RX %s", mono, msg)
			if msg == "END" {
				break
			}
			got++
			reply := []byte("ACK " + msg)
			pc.WriteTo(reply, addr)
			tr.Add("%d|server|TX %s", time.Now().UnixNano(), string(reply))
		}
		tr.Add("%d|server|END rx=%d", time.Now().UnixNano(), got)
		fmt.Printf("WALL_HASH node=server events=%d fnv1a=%016x\n", len(tr.Lines), tr.FNV())
		os.WriteFile("wall-server.trace", []byte(tr.Text()), 0o644)
		return
	}

	pc, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		fmt.Fprintln(os.Stderr, "listen:", err)
		os.Exit(1)
	}
	dst, _ := net.ResolveUDPAddr("udp4", fmt.Sprintf("127.0.0.1:%d", *port))
	buf := make([]byte, 256)
	for seq := 0; seq < *n; seq++ {
		payload := rng.Next()
		req := fmt.Sprintf("REQ-%d-%016x", seq, payload)
		tr.Add("%d|client|TX %s", time.Now().UnixNano(), req)
		pc.WriteTo([]byte(req), dst)
		pc.SetReadDeadline(time.Now().Add(2 * time.Second))
		nr, _, err := pc.ReadFrom(buf)
		if err != nil {
			tr.Add("%d|client|MISS %d", time.Now().UnixNano(), seq)
			continue
		}
		tr.Add("%d|client|RX %s", time.Now().UnixNano(), string(buf[:nr]))
		time.Sleep(time.Millisecond)
	}
	tr.Add("%d|client|TX END", time.Now().UnixNano())
	pc.WriteTo([]byte("END"), dst)
	fmt.Printf("WALL_HASH node=client events=%d fnv1a=%016x\n", len(tr.Lines), tr.FNV())
	os.WriteFile("wall-client.trace", []byte(tr.Text()), 0o644)
	_ = strconv.Itoa
}

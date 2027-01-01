package main

import (
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"fmt"
	"os"
	"strings"
	"syscall"
)

func mount(sf, tgt, fst string) {
	_ = os.MkdirAll(tgt, 0755)
	_ = syscall.Mount(sf, tgt, fst, 0, "")
}

func compute() string {
	h := sha256.New()
	x := uint64(0x9e3779b97f4a7c15)
	var b [8]byte
	for i := 0; i < 200000; i++ {
		x ^= x << 13
		x ^= x >> 7
		x ^= x << 17
		binary.LittleEndian.PutUint64(b[:], x)
		h.Write(b[:])
	}
	return hex.EncodeToString(h.Sum(nil))
}

func halt() {
	if os.Getpid() == 1 {
		_ = syscall.Reboot(0x4321fedc)
	}
	select {}
}

func main() {
	mount("proc", "/proc", "proc")
	mount("sysfs", "/sys", "sysfs")
	mount("devtmpfs", "/dev", "devtmpfs")

	h0 := compute()
	tty, err := os.OpenFile("/dev/ttyS0", os.O_RDWR, 0)
	if err != nil {
		tty = os.NewFile(1, "stdout")
	}
	fmt.Fprintf(tty, "\nTREE_READY H0=%s\n", h0)

	line := make([]byte, 0, 64)
	buf := make([]byte, 16)
	for {
		n, err := tty.Read(buf)
		for i := 0; i < n; i++ {
			line = append(line, buf[i])
			if buf[i] == '\n' {
				goto got
			}
		}
		if err != nil && n == 0 {
			if err != nil && err.Error() == "EOF" {
				continue
			}
		}
	}
got:
	inp := strings.TrimRight(string(line), "\r\n")
	sum := sha256.Sum256(append([]byte(h0+"\n"+inp+"\n")))
	fmt.Fprintf(tty, "TREE_LEAF input=%s H=%s\n", inp, hex.EncodeToString(sum[:]))
	halt()
}

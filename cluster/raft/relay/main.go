package main

import (
	"encoding/binary"
	"fmt"
	"io"
	"net"
	"os"
	"strconv"
	"strings"
	"time"
)

func splitmix64(x uint64) uint64 {
	x += 0x9e3779b97f4a7c15
	z := x
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

func lost(seed uint64, seq int) bool {
	return splitmix64(seed*1000003+uint64(seq))%5 == 0
}

func readFrames(r io.Reader) ([]byte, error) {
	hdr := make([]byte, 4)
	if _, err := io.ReadFull(r, hdr); err != nil {
		return nil, err
	}
	n := binary.BigEndian.Uint32(hdr)
	if n > 70000 {
		return nil, fmt.Errorf("frame too big %d", n)
	}
	b := make([]byte, n)
	if _, err := io.ReadFull(r, b); err != nil {
		return nil, err
	}
	return b, nil
}

func writeFrame(w io.Writer, b []byte) error {
	hdr := make([]byte, 4)
	binary.BigEndian.PutUint32(hdr, uint32(len(b)))
	if _, err := w.Write(hdr); err != nil {
		return err
	}
	_, err := w.Write(b)
	return err
}

// find "REQ-<digits>" anywhere in frame
func reqSeq(b []byte) (int, bool) {
	for i := 0; i+4 <= len(b); i++ {
		if b[i] == 'R' && b[i+1] == 'E' && b[i+2] == 'Q' && b[i+3] == '-' {
			j := i + 4
			for j < len(b) && b[j] >= '0' && b[j] <= '9' {
				j++
			}
			if j > i+4 {
				v, _ := strconv.Atoi(string(b[i+4 : j]))
				return v, true
			}
		}
	}
	return 0, false
}

func main() {
	seed, _ := strconv.ParseUint(os.Args[1], 10, 64)
	portA := os.Args[2]
	portB := os.Args[3]
	dropA := os.Args[4] == "1" // apply loss on A->B
	delayUs, _ := strconv.Atoi(os.Args[5])
	delay := time.Duration(delayUs) * time.Microsecond
	la, _ := net.Listen("tcp", "127.0.0.1:"+portA)
	lb, _ := net.Listen("tcp", "127.0.0.1:"+portB)
	var ca, cb net.Conn
	type tagged struct {
		c net.Conn
		p string
	}
	tch := make(chan tagged, 2)
	go func() { c, _ := la.Accept(); tch <- tagged{c, "A"} }()
	go func() { c, _ := lb.Accept(); tch <- tagged{c, "B"} }()
	for i := 0; i < 2; i++ {
		t := <-tch
		if t.p == "A" {
			ca = t.c
		} else {
			cb = t.c
		}
	}
	done := make(chan struct{}, 2)
	go func() { // A -> B
		defer func() { done <- struct{}{} }()
		dropped, fwd := 0, 0
		for {
			b, err := readFrames(ca)
			if err != nil {
				fmt.Printf("A->B closed (%v) fwd=%d dropped=%d\n", err, fwd, dropped)
				return
			}
			if dropA {
				if seq, ok := reqSeq(b); ok && lost(seed, seq) {
					dropped++
					fmt.Printf("DROP REQ-%d\n", seq)
					continue
				}
			}
			if delay > 0 {
				time.Sleep(delay)
			}
			if err := writeFrame(cb, b); err != nil {
				return
			}
			fwd++
		}
	}()
	go func() { // B -> A
		defer func() { done <- struct{}{} }()
		fwd := 0
		for {
			b, err := readFrames(cb)
			if err != nil {
				fmt.Printf("B->A closed (%v) fwd=%d\n", err, fwd)
				return
			}
			if delay > 0 {
				time.Sleep(delay)
			}
			if err := writeFrame(ca, b); err != nil {
				return
			}
			fwd++
		}
	}()
	<-done
	<-done
	_ = strings.TrimSpace
}

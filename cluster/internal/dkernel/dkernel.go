// Package dkernel holds the deterministic kernel components shared by every
// node in the multi-node demo: seeded RNG, trace hashing, virtual-time units.
// The constants mirror world-balance's seed format (FNV-1a 64) and its
// per-task SplitMix64 RNG (kernel/a3).
package dkernel

import (
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"fmt"
)

const (
	FNVOffset uint64 = 0xcbf29ce484222325
	FNVPrime  uint64 = 0x100000001b3
)

// SplitMix64 is the mixing function from the MULTI relay and world-balance a3.
func SplitMix64(x uint64) uint64 {
	x += 0x9e3779b97f4a7c15
	z := x
	z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9
	z = (z ^ (z >> 27)) * 0x94d049bb133111eb
	return z ^ (z >> 31)
}

// Stream is a deterministic per-node random stream. Each draw is derived from
// (seed, node, domain, counter) instead of a shared sequential generator, so
// two nodes never interleave a global RNG state.
type Stream struct {
	base uint64
	ctr  uint64
}

func NewStream(seed uint64, node int, domain uint64) *Stream {
	base := SplitMix64(seed ^ (uint64(node)+1)*0x9e3779b97f4a7c15 ^ domain*0xd6e8feb86659fd93)
	return &Stream{base: base}
}

func (s *Stream) Next() uint64 {
	s.ctr++
	return SplitMix64(s.base + s.ctr*0x9e3779b97f4a7c15)
}

func (s *Stream) Intn(n uint64) uint64 {
	if n == 0 {
		return 0
	}
	return s.Next() % n
}

func (s *Stream) Seed() uint64 { return s.base }

// Trace is an append-only deterministic trace. Lines are hashed in order with
// FNV-1a 64 (the seed/trace hash of world-balance) and SHA-256 alongside.
type Trace struct {
	Lines  []string
	fnv    uint64
	sha    [32]byte
	hasher interface{ Write([]byte) (int, error) }
}

func NewTrace() *Trace {
	return &Trace{fnv: FNVOffset, hasher: sha256.New()}
}

func (t *Trace) Add(format string, args ...any) {
	line := fmt.Sprintf(format, args...)
	t.Lines = append(t.Lines, line)
	b := []byte(line)
	b = append(b, '\n')
	for _, c := range b {
		t.fnv ^= uint64(c)
		t.fnv *= FNVPrime
	}
	t.hasher.Write(b)
}

func (t *Trace) FNV() uint64 { return t.fnv }

func (t *Trace) SHA256() string {
	// hasher is a hash.Hash; type assert lazily so the struct stays copyable.
	sum := t.hasher.(interface{ Sum([]byte) []byte }).Sum(nil)
	return hex.EncodeToString(sum)
}

func (t *Trace) Text() string {
	out := make([]byte, 0, 64*len(t.Lines))
	for _, l := range t.Lines {
		out = append(out, l...)
		out = append(out, '\n')
	}
	return string(out)
}

// PutU64 / GetU64 are the fixed little-endian wire encoding used over sockets.
func PutU64(b []byte, v uint64) { binary.LittleEndian.PutUint64(b, v) }
func GetU64(b []byte) uint64    { return binary.LittleEndian.Uint64(b) }

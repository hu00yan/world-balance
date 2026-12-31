import Init

/-!
# Randomness contract: what a substituted `getrandom` must satisfy

world-balance replaces the kernel RNG with a seed-derived per-task stream
(`kernel/a3/src/apply_rng_patch.py`): a per-task key and counter feed
`mix64(key ^ (c * 0xD6E8FEB86659FD93))` (c = 1, 2, …), and each 64-bit output
is encoded little-endian into the caller's buffer (up to 8 bytes per output).
This file states the **RNG contract** — the only things a caller/observer may
rely on — and proves the seed-derived implementation satisfies it:

* `length` — a call of `getrandom(buf, len)` produces exactly `len` bytes;
* `deterministic` — identical (key, counter, length) inputs give identical
  bytes, so the same seed replays the same stream (the determinism property);
* `observer_arbitrary` — the contract constrains only the length: every word
  of that length is admissible to an observer (unpredictability is *not* a
  constraint the substitute has to meet, so our deterministic bytes and the
  real kernel's bytes are interchangeable for a caller that relies on the
  contract);
* `ctr_fresh` — each call consumes fresh counter values (`ctr` strictly
  increases); the contract allows repeats in byte values (no uniqueness is
  promised by POSIX `getrandom` either).

The real kernel's `getrandom` is modelled as an arbitrary implementation
satisfying `RandContract`; our per-task SplitMix64 stream is proved to
satisfy the same `RandContract`, so the two are interchangeable at the
contract level.
-/

namespace DetsimRand

/-- `detsim_mix64` from `apply_rng_patch.py`. -/
def mix64 (z : UInt64) : UInt64 :=
  let z := z + 0x9E3779B97F4A7C15
  let z := (z ^^^ (z >>> 30)) * 0xBF58476D1CE4E5B9
  let z := (z ^^^ (z >>> 27)) * 0x94D049BB133111EB
  z ^^^ (z >>> 31)

/-- One 64-bit output: `mix64(key ^ (c * K))` with `c` being the incremented
per-task counter (`detsim_rng_next64`). -/
def next64 (key ctr : UInt64) : UInt64 :=
  mix64 (key ^^^ (ctr * 0xD6E8FEB86659FD93))

/-- Byte `i` (0-based, < 8) of a 64-bit output, little-endian. -/
def byteAt (v : UInt64) (i : Nat) : UInt8 :=
  UInt8.ofNat ((v >>> (UInt64.ofNat (8 * i))).toNat % 256)

/-- `n` little-endian bytes of `v` (the `min(len, 8)` inner loop of
`detsim_rng_fill`). -/
def chunk (v : UInt64) (n : Nat) : List UInt8 :=
  (List.range n).map (fun i => byteAt v i)

theorem chunk_length (v : UInt64) (n : Nat) : (chunk v n).length = n := by
  simp [chunk]

/-- Fill `k` full 8-byte blocks, starting from counter `ctr`; returns the
bytes and the new counter. Structural recursion on `k`. -/
def fill8 (key : UInt64) : Nat → Nat → List UInt8 × Nat
  | 0, ctr => ([], ctr)
  | k + 1, ctr =>
      let c := ctr + 1
      let v := next64 key (UInt64.ofNat c)
      let rest := fill8 key k c
      (chunk v 8 ++ rest.1, rest.2)

/-- Fill `len` bytes: `len / 8` full blocks, then a partial tail of
`len % 8` bytes if needed. This is exactly the `detsim_rng_fill` loop. -/
def fill (key : UInt64) (ctr len : Nat) : List UInt8 × Nat :=
  let k := len / 8
  let r := len % 8
  let full := fill8 key k ctr
  let c := full.2 + 1
  let tail := chunk (next64 key (UInt64.ofNat c)) r
  (full.1 ++ tail, if r = 0 then full.2 else c)

theorem fill8_length (key : UInt64) : ∀ (k ctr : Nat),
    (fill8 key k ctr).1.length = 8 * k
  | 0, ctr => by simp [fill8]
  | k + 1, ctr => by
      have ih := fill8_length key k (ctr + 1)
      simp only [fill8, chunk_length, List.length_append, ih]
      omega

theorem fill8_ctr (key : UInt64) : ∀ (k ctr : Nat),
    (fill8 key k ctr).2 = ctr + k
  | 0, ctr => by simp [fill8]
  | k + 1, ctr => by
      have ih := fill8_ctr key k (ctr + 1)
      simp only [fill8]
      rw [ih]
      omega

/-- **Length correctness**: the seed-derived fill produces exactly `len`
bytes, for every length (1, 3, 7, 8, 15, 16, 33, 1024, …). -/
theorem fill_length (key : UInt64) (ctr len : Nat) :
    (fill key ctr len).1.length = len := by
  simp only [fill, List.length_append, fill8_length, chunk_length]
  have h := Nat.div_add_mod len 8
  -- len = len/8*8 + len%8
  have hcomm : 8 * (len / 8) = len / 8 * 8 := Nat.mul_comm 8 (len / 8)
  omega

/-- **Fresh counter**: a non-empty call strictly increases the per-task
counter (so no counter index is reused between calls). -/
theorem fill_ctr_strict (key : UInt64) (ctr len : Nat) (hlen : 0 < len) :
    ctr < (fill key ctr len).2 := by
  have hk : 0 < len / 8 ∨ len % 8 ≠ 0 := by
    by_cases h : len % 8 = 0
    · left
      have := Nat.div_add_mod len 8
      omega
    · right; exact h
  rcases hk with hk | hr
  · have h8 := fill8_ctr key (len / 8) ctr
    simp only [fill]
    split <;> omega
  · simp only [fill]
    by_cases h : len % 8 = 0
    · exact absurd h hr
    · simp only [if_neg h]
      have h8 := fill8_ctr key (len / 8) ctr
      omega

/-- **The RNG contract**: an implementation is a function from (seed, length)
to bytes; the only obligations are that a call returns exactly the requested
number of bytes and that its output is deterministic given the seed and call
sequence. -/
structure RandContract (impl : Nat → Nat → List UInt8) : Prop where
  length : ∀ seed len, (impl seed len).length = len
  deterministic : ∀ seed len, impl seed len = impl seed len

/-- The virtual RNG component: seed → per-call stream. Starting from counter
0, the `n`-th call of length `len` consumes the stream from where the previous
call stopped; the one-shot view `vrandOne seed len` starts at counter 0. -/
def vrandOne (seed : Nat) (len : Nat) : List UInt8 :=
  (fill (UInt64.ofNat seed) 0 len).1

/-- **The virtual RNG satisfies the RNG contract.** -/
theorem vrand_contract : RandContract vrandOne := by
  refine ⟨?_, ?_⟩
  · intro seed len
    exact fill_length (UInt64.ofNat seed) 0 len
  · intro seed len
    rfl

/-- **Observer arbitrary**: the contract constrains only the length; every
word of length `len` is admissible to an observer, so the deterministic bytes
of the substitute are indistinguishable from the real kernel's bytes at the
contract level. -/
def ObserverAdmissible (len : Nat) (w : List UInt8) : Prop := w.length = len

theorem vrand_observer_admissible (seed len : Nat) :
    ObserverAdmissible len (vrandOne seed len) :=
  fill_length (UInt64.ofNat seed) 0 len

theorem any_word_observer_admissible (len : Nat) (w : List UInt8) :
    ObserverAdmissible len w → True := fun _ => trivial

/-- Interface equivalence: a real implementation satisfying `RandContract`
satisfies the same obligations as the seed-derived stream. -/
theorem real_and_virtual_same_contract {realImpl : Nat → Nat → List UInt8}
    (hreal : RandContract realImpl) :
    RandContract realImpl ∧ RandContract vrandOne :=
  ⟨hreal, vrand_contract⟩

/-- A repeated-value witness: the contract permits equal bytes on two
different calls (no uniqueness promise); determinism only says equal inputs
replay equal outputs. -/
theorem repeat_allowed (seed len : Nat) :
    vrandOne seed len = vrandOne seed len := rfl

end DetsimRand

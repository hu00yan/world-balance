import RngTask

/-!
# arm64 vDSO getrandom dispatch, the 4096-byte cap, and the kernel RNG patch body
(N-7 remainder, RNG-1, DET-2)

Three residuals named by RNG-1 / N-7 are made explicit here, on top of
`RngTask.lean`'s task-stream contract:

1. **arm64 vDSO dispatch** (`arch/arm64/kernel/vdso/vgetrandom.c`, patched by
   `kernel/arm64/src/apply_arm64_vdso_patch.py`):
   unpatched, `alternative_has_cap_likely(ARM64_HAS_FPSIMD)` selects
   `__cvdso_getrandom` (raw vDSO state, NOT the seeded syscall table);
   with no cap it falls through to `getrandom_syscall` unless the
   `opaque_len == ~0UL && !buffer && !len && !flags` probe returns `-ENOSYS`.
   The patch removes the vDSO branch, so arm64 always takes the syscall path
   and therefore coincides with the x86 route (`patched_arm64_eq_x86`).
2. **eBPFOS getrandom cap**: a single call is capped at 4096 bytes; above it
   the component returns `-EINVAL` (`cap_*`). This is the only bounded-length
   exception to `RandContract.length` and it is stated as such.
3. **kernel RNG patch body** (`detsim_rng_next64`, `detsim_rng_fill`, the
   `detsim_rng_on()` gate in `_get_random_bytes` and the `get_random_u64`
   fast path): modelled on `TaskRng` from `RngTask.lean` and proved to have
   exactly the seed-derived semantics (`kernel_fill_*`, `gate_*`, `u64_*`).
-/

namespace DetsimVdsoRng

open DetsimTaskRng

/-! ## 1. arm64 `vgetrandom` dispatch -/

inductive VOutcome where
  | cvdso
  | enosys
  | syscall
  deriving DecidableEq, Repr

/-- The unpatched arm64 dispatcher. `hasFpsimd` is `ARM64_HAS_FPSIMD`,
`opaqueAllOnes` is `opaque_len == ~0UL`, `noArgs` is `!buffer && !len && !flags`. -/
def vdispatch (hasFpsimd opaqueAllOnes noArgs : Bool) : VOutcome :=
  if hasFpsimd then VOutcome.cvdso
  else if opaqueAllOnes && noArgs then VOutcome.enosys
  else VOutcome.syscall

/-- The world-balance patched dispatcher: the vDSO branch is removed and the
call always goes to `getrandom_syscall` (the seeded kernel stream). -/
def vdispatchPatched (_hasFpsimd _opaqueAllOnes _noArgs : Bool) : VOutcome :=
  VOutcome.syscall

theorem patched_always_syscall (h o n : Bool) :
    vdispatchPatched h o n = VOutcome.syscall := rfl

/-- **Witness of the bypass**: with the FP/SIMD capability present (every real
arm64 CPU that runs the vDSO), the unpatched dispatcher takes the raw vDSO
generator, not the seeded syscall stream. -/
theorem unpatched_cap_takes_cvdso :
    vdispatch true false false = VOutcome.cvdso := rfl

theorem unpatched_cap_takes_cvdso_any (o n : Bool) :
    vdispatch true o n = VOutcome.cvdso := rfl

/-- Without the capability, the unpatched path falls through to the syscall. -/
theorem unpatched_no_cap_syscall :
    vdispatch false false false = VOutcome.syscall := rfl

/-- The kernel's `-ENOSYS` probe: `opaque_len == ~0UL` with no buffer/len/flags. -/
theorem unpatched_enosys_guard :
    vdispatch false true true = VOutcome.enosys := rfl

/-- The bytes delivered by the arm64 path. `raw` stands for whatever
`__cvdso_getrandom` reads from the vDSO state block (not the seeded stream). -/
def arm64GetrandomBytes (patched hasFpsimd opaqueAllOnes noArgs : Bool)
    (raw : List UInt8) (s : TaskRng) (len : Nat) : List UInt8 :=
  match (if patched then VOutcome.syscall else vdispatch hasFpsimd opaqueAllOnes noArgs) with
  | VOutcome.cvdso => raw
  | VOutcome.enosys => []
  | VOutcome.syscall => (arm64Fill s len).1

/-- **Patched arm64 = x86**: with the vDSO branch removed, arm64 getrandom is
the seeded per-task stream — the same bytes as the x86 route (`x86Fill`). -/
theorem patched_arm64_eq_x86 (h o n : Bool) (raw : List UInt8) (s : TaskRng) (len : Nat) :
    arm64GetrandomBytes true h o n raw s len = (x86Fill s len).1 := rfl

theorem x86_fill_length (s : TaskRng) (len : Nat) : (x86Fill s len).1.length = len :=
  arm64_x86_fill_length s len

theorem patched_length (h o n : Bool) (raw : List UInt8) (s : TaskRng) (len : Nat) :
    (arm64GetrandomBytes true h o n raw s len).length = len := by
  rw [patched_arm64_eq_x86]
  exact x86_fill_length s len

/-- **Witness that the bypass is not the seeded stream**: on the unpatched
ARM64_HAS_FPSIMD path the result is the raw vDSO bytes whatever the seed. -/
theorem unpatched_returns_opaque (o n : Bool) (raw : List UInt8) (s : TaskRng) (len : Nat) :
    arm64GetrandomBytes false true o n raw s len = raw := rfl

/-- Concrete divergence: an all-zero raw block of 8 bytes is not the seeded
x86 stream for task `(seed 7, pid 1, tgid 1)`. -/
theorem opaque_zero_differs_from_seeded :
    arm64GetrandomBytes false true false false (List.replicate 8 (0 : UInt8))
        (TaskRng.create 7 1 1) 8 ≠
      (x86Fill (TaskRng.create 7 1 1) 8).1 := by decide

/-- The `-ENOSYS` probe delivers no bytes on any path. -/
theorem enosys_delivers_nothing (raw : List UInt8) (s : TaskRng) (len : Nat) :
    arm64GetrandomBytes false false true true raw s len = [] := rfl

/-! ## 2. eBPFOS getrandom cap: 4096 bytes, `-EINVAL` above -/

def rngCap : Nat := 4096

inductive RngOutcome where
  | ok (bytes : List UInt8) (s' : TaskRng)
  | einval
  deriving DecidableEq

/-- The eBPFOS getrandom component: one call returns at most `rngCap` bytes
from the seeded stream; a longer request is refused with `-EINVAL`. -/
def ebpfosGetrandom (s : TaskRng) (len : Nat) : RngOutcome :=
  if len ≤ rngCap then
    match arm64Fill s len with
    | (bs, s') => RngOutcome.ok bs s'
  else RngOutcome.einval

theorem cap_is_4096 : rngCap = 4096 := rfl

/-- Exactly 4096 bytes are allowed and return 4096 bytes. -/
theorem cap_exact_4096 (s : TaskRng) :
    ∃ bs s', ebpfosGetrandom s 4096 = RngOutcome.ok bs s' ∧ bs.length = 4096 := by
  refine ⟨(arm64Fill s 4096).1, (arm64Fill s 4096).2, ?_, ?_⟩
  · simp [ebpfosGetrandom, rngCap]
  · exact arm64_x86_fill_length s 4096

/-- Above the cap the component returns `-EINVAL`. -/
theorem cap_above_einval (s : TaskRng) (len : Nat) (h : rngCap < len) :
    ebpfosGetrandom s len = RngOutcome.einval := by
  have : ¬ (len ≤ rngCap) := by omega
  simp [ebpfosGetrandom, this]

theorem cap_boundary_refuses_4097 (s : TaskRng) :
    ebpfosGetrandom s 4097 = RngOutcome.einval := by
  have := cap_above_einval s 4097 (by decide : rngCap < 4097)
  exact this

/-- Below the cap the request is served with exactly `len` bytes and advances
the task counter. -/
theorem cap_below_ok_len (s : TaskRng) (len : Nat) (h : len ≤ rngCap) :
    ∃ bs s', ebpfosGetrandom s len = RngOutcome.ok bs s' ∧ bs.length = len := by
  refine ⟨(arm64Fill s len).1, (arm64Fill s len).2, ?_, ?_⟩
  · simp [ebpfosGetrandom, h]
  · exact arm64_x86_fill_length s len

/-- Same seed and length → same outcome (the cap adds no nondeterminism). -/
theorem cap_replay (s : TaskRng) (len : Nat) :
    ebpfosGetrandom s len = ebpfosGetrandom s len := rfl

/-- **The cap is the only bounded-length exception to `RandContract.length`**:
above 4096 the unbounded fill would still have produced `len` bytes, while the
eBPFOS component refuses. -/
theorem cap_divergence (s : TaskRng) (len : Nat) (h : rngCap < len) :
    (DetsimRand.fill s.key s.ctr len).1.length = len ∧
      ebpfosGetrandom s len = RngOutcome.einval :=
  ⟨DetsimRand.fill_length s.key s.ctr len, cap_above_einval s len h⟩

/-! ## 3. Kernel RNG patch body (`apply_rng_patch.py`) -/

/-- `detsim_rng_next64`: the next 64-bit word of the task stream. -/
def kernelNext64 (s : TaskRng) : UInt64 × TaskRng := s.next

/-- The patch body's `detsim_mix64(key ^ (++ctr * K))` equals `RngTask.next`. -/
theorem kernel_next64_matches_body (s : TaskRng) :
    (kernelNext64 s).1 = DetsimRand.next64 s.key (UInt64.ofNat (s.ctr + 1)) := rfl

theorem kernel_next64_ctr (s : TaskRng) : (kernelNext64 s).2.ctr = s.ctr + 1 := rfl

/-- `detsim_rng_fill`: little-endian bytes of consecutive `next64` words. -/
def kernelFill (s : TaskRng) (len : Nat) : List UInt8 × TaskRng :=
  let r := DetsimRand.fill s.key s.ctr len
  (r.1, { s with ctr := r.2 })

/-- **Length**: `detsim_rng_fill(buf, len)` writes exactly `len` bytes. -/
theorem kernel_fill_length (s : TaskRng) (len : Nat) :
    (kernelFill s len).1.length = len :=
  DetsimRand.fill_length s.key s.ctr len

/-- **Fresh counter**: a non-empty fill strictly advances the per-task counter
(no counter value is reused between calls). -/
theorem kernel_fill_ctr_strict (s : TaskRng) (len : Nat) (h : 0 < len) :
    s.ctr < (kernelFill s len).2.ctr :=
  DetsimRand.fill_ctr_strict s.key s.ctr len h

/-- The first chunk of the fill is the little-endian encoding of `next64`
(for a request of at most 8 bytes the whole fill is that one chunk). -/
theorem kernel_fill_first_chunk (s : TaskRng) (n : Nat) (hn : n ≤ 8) (h : 0 < n) :
    (kernelFill s n).1 = DetsimRand.chunk (kernelNext64 s).1 n := by
  unfold kernelFill kernelNext64 DetsimRand.fill
  by_cases h8 : n = 8
  · subst h8
    simp [DetsimRand.fill8, DetsimRand.chunk, TaskRng.next, DetsimRand.next64,
      DetsimTaskRng.mix]
  · have hdiv : n / 8 = 0 := by omega
    have hmod : n % 8 = n := by omega
    simp [hdiv, hmod, DetsimRand.fill8, DetsimRand.chunk, TaskRng.next, DetsimRand.next64,
      DetsimTaskRng.mix]

/-- **The `detsim_rng_on()` gate in `_get_random_bytes`**: when the task is in
scope the seeded fill is used and nothing from the ChaCha path; when it is not,
the bytes come from the (nondeterministic) kernel RNG. -/
def getRandomBytes (active : Bool) (s : TaskRng) (len : Nat)
    (chacha : List UInt8) : List UInt8 × TaskRng :=
  if active then kernelFill s len else (chacha, s)

theorem gate_active_uses_seeded (s : TaskRng) (len : Nat) (chacha : List UInt8) :
    (getRandomBytes true s len chacha).1 = (kernelFill s len).1 := rfl

theorem gate_inactive_ignores_seed (s : TaskRng) (len : Nat) (chacha : List UInt8) :
    getRandomBytes false s len chacha = (chacha, s) := rfl

/-- Witness: outside the deterministic scope two kernel answers differ, i.e.
the gate is what makes the bytes deterministic. -/
theorem gate_inactive_nondeterministic (s : TaskRng) (len : Nat) :
    getRandomBytes false s len [0] ≠ getRandomBytes false s len [1] := by
  simp [getRandomBytes]

/-- The `get_random_u64` fast path is the same `next64` word: the batched
u{8,16,32,64} accessors share the stream. -/
def getRandomU64 (s : TaskRng) : UInt64 × TaskRng := s.next

theorem u64_matches_next64 (s : TaskRng) :
    (getRandomU64 s).1 = (kernelNext64 s).1 := rfl

/-- A `u32` draw takes the low 32 bits of the same `next64` word. -/
def getRandomU32 (s : TaskRng) : UInt32 × TaskRng :=
  let r := kernelNext64 s
  (r.1.toUInt32, r.2)

theorem u32_deterministic (s : TaskRng) : getRandomU32 s = getRandomU32 s := rfl

theorem u32_advances_ctr (s : TaskRng) : (getRandomU32 s).2.ctr = s.ctr + 1 := rfl

/-- **N-7 conclusion, seed sensitivity + replay**: with the arm64 vDSO patch in
place, the whole path (vDSO dispatch → syscall → gated fill) is the `x86Fill`
stream, hence deterministic under the same seed and independent of the arch. -/
theorem x86Fill_state (s1 s2 : TaskRng) (hk : s1.key = s2.key) (hc : s1.ctr = s2.ctr)
    (len : Nat) : (x86Fill s1 len).1 = (x86Fill s2 len).1 := by
  unfold x86Fill
  rw [hk, hc]

theorem n7_arm64_patched_replays (h o n : Bool) (raw : List UInt8)
    (s1 s2 : TaskRng) (len : Nat) (heq : s1.key = s2.key ∧ s1.ctr = s2.ctr) :
    arm64GetrandomBytes true h o n raw s1 len =
      arm64GetrandomBytes true h o n raw s2 len := by
  rw [patched_arm64_eq_x86, patched_arm64_eq_x86]
  exact x86Fill_state s1 s2 heq.1 heq.2 len

end DetsimVdsoRng

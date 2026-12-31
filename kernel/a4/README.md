# detsim A4 — whole-guest determinism integration

## What is integrated (one guest, one boot per run)

Guest kernel: egress-a `/home/boxd/detsimA4/bzImage.rng` (6.12.99, sha256
`3108cdef70c0462af47fb6ea6b7ccfe8e49a13153932889045d11fc48cbff00e`), built with:

1. **vDSO patch** (kernel): `arch_vdso_clocksource_ok()` returns false so
   glibc-using binaries (`busybox date`) take the syscall path; `__vdso_time()` →
   `clock_gettime_fallback`.
2. **eBPF clock rewrite** (raw tracepoint `sys_enter/sys_exit`, syscall 228 and
   `gettimeofday` 96; the pointer is saved at `sys_enter` from `si` / `di`):
   `detsim_eff.c`, FTLC-compiled, hand-written BPF insns, seed encoded in the
   initial counter value. Both calls share one counter: `clock_gettime` ts =
   `1700000000 + (seed*1e6 + n)/1000`, `gettimeofday` = `1700000000 +
   (seed*1e6 + n)/1000` sec + `(n%1000)*1000` usec (`timeval`). The
   `gettimeofday(2)` hook was added 2027-01-01 — previously x86 never hooked
   syscall 96 (masked because the old consumer only called `time()`); see the
   arm64 parity doc for the gap.
3. **Kernel deterministic RNG** (A3 patch, `detsim_rng.seed=<seed>` cmdline):
   getrandom/get_random_bytes go through the per-task seed-derived stream.
   (An eBPF getrandom rewrite variant also exists as mask bit 2 and was validated
   separately: 100/100 identical, hash `f5b8531da5960292`.)
4. **fmod_ret on `__x64_sys_time`** (syscall boundary): `detsim_eff.c` BTF-walker +
   `BPF_MODIFY_RETURN` link; `syscall(SYS_time)` = `1700000000 + seed*1000 + n`.
   (Updated from the original hook on `ktime_get_real_seconds`, which the SPEED lane
   measured as the most expensive piece at +0.70 µs/op because pwrite/pread also read
   it for timestamps. The syscall-boundary hook skips the body, so a non-NULL
   `time_t *` argument is not written — use `time(NULL)`/`clock_gettime`. Verified
   2/2 identical `TRACE n=96 hash=e85134530a09a6b8` on this workload with the full
   stack + `mitigations=off pti=off`.)
5. **Timer / interrupt effect layer**: fmod_ret on `__x64_sys_clock_nanosleep`
   and `__x64_sys_nanosleep` returns 1 immediately (skips the real hrtimer sleep),
   so sleeps complete on the virtual timeline without real expiry jitter. Note:
   this is a syscall-boundary timer effect; real APIC/hrtimer interrupts still
   fire, but with sched_ext `SCX_SLICE_INF` and no real sleep durations they do
   not alter observable scheduling order.
6. **sched_ext FIFO** (A2 `detsched.bpf.o`): `select_cpu`→0, single DSQ FIFO,
   `SCX_SLICE_INF`; all user tasks serialize on vCPU 0 deterministically.
7. **glibc vDSO consumer**: workload runs `/bin/busybox date +%s` and folds the
   value into the trace hash; this is what makes the vDSO patch necessary.

Workload (`src/workload.c`, FTLC): 4 threads × 24 iterations; each iteration:
`clock_nanosleep(1.0–1.6 ms)` + small spin + `clock_gettime(CLOCK_MONOTONIC)` +
`getrandom(8)` + `syscall(SYS_time)` + `gettimeofday` (glibc) + atomic slot claim +
`sched_yield`; main computes FNV-1a hash over the 96-record log (including the
`gettimeofday` sec/usec fields) plus busybox date and prints
`TRACE n=96 hash=<16 hex> date=<sec>`.

Boot: `bash src/run2.sh bzImage.rng <seed> 13 1 1 1`
(cmdline `ds.seed=<seed> ds.mask=13 ds.scx=1 detsim_rng.seed=<seed>`,
`-smp 1 -m 1024 -enable-kvm -cpu host`). One full run ≈ 3–4 s.
Mask bits: 1=clock rawtp, 2=rand rawtp (unused in mask 13), 4=fmod_ret time,
8=fmod_ret timer sleep skip.

## Acceptance results (all on egress-a, re-measured 2027-01-01 with the gettimeofday hook)

| arm | runs | distinct hashes | result |
|---|---|---|---|
| full integration, seed=1 (mask 13, scx 1, kernel rng) | 100 | **1** (`7b723751aa86c9b5`) | PASS |
| full integration, seed=2 | 20 | **1** (`8976574a764f24f8`) | seed changes result |
| remove vDSO patch (rebuilt `bzImage.novdso2`) | 10 | 2 | nondeterministic |
| remove eBPF clock rewrite (mask 12, drops 228+96) | 10 | 10 | nondeterministic |
| remove kernel RNG (`detsim_rng.seed` omitted) | 10 | 10 | nondeterministic |
| remove fmod_ret time (mask 9) | 10 | 2 | nondeterministic |
| remove timer effect (mask 5) | 10 | 10 | nondeterministic |
| remove sched_ext (scx 0) | 10 | 10 | nondeterministic |

Both seed hashes are **identical to the arm64 numbers** (`7b723751aa86c9b5` /
`8976574a764f24f8` in `kernel/arm64/results/`): the A4 workload now hashes the same
on x86 and arm64 (cross-architecture parity, `docs/arm64-parity.md`). For the vDSO
and fmod_ret-time arms the raw observable is wall-clock epoch at 1 s resolution, so
the parallel batch sees 2 distinct values; any distinct > 1 is nondeterministic.
The vDSO ablation kernel was rebuilt from scratch for this run because the old
`bzImage.novdso` on egress-a still contained the vDSO patch (it gave 10/10 identical,
a false pass). Raw files: `results/out_gtod_*.txt`.

Earlier eBPF-getrandom variant (mask 15, bzImage.patched2): 100/100 identical
(`f5b8531da5960292`), seed 2 → `0841dc5942a11726`; same six ablations all
nondeterministic (10 runs each: 10/10 for clock/rand/timer/scx, 4/10 for
vdso/fmod). Earlier full-integration hashes before the `gettimeofday` hook and
workload change were `0d91573572bd6147` (seed 1) / `83362aeb5217d5be` (seed 2).

## Files

- `src/detsim_eff.c` — unified FTLC eBPF loader (clock rewrite, getrandom
  rewrite, fmod_ret time, fmod_ret sleep-skip; `--` command wrapper).
- `src/workload.c`, `src/init`, `src/build.sh` — workload, initrd init, build.
- `src/run1.sh`, `src/run2.sh`, `src/one.sh`, `src/one2.sh` — guest runner scripts
  (`run2.sh` adds `detsim_rng.seed`).
- `results/out_gtod_s1_100.txt`, `out_gtod_s2_20.txt`, `out_gtod_abl_*.txt` —
  current acceptance (2027-01-01, includes `gettimeofday`); `out_rng_s1_100.txt`,
  `out_rng_s2_20.txt`, `out_full100.txt` (eBPF-rand variant), `out_arm_*.txt` —
  earlier 2026-12-31 runs (before `gettimeofday` was folded in).

Reproduce from egress-a:
```bash
cd /home/boxd/detsimA4
~/ftlc -O2 -o detsim_eff src/detsim_eff.c
~/ftlc -O2 -pthread -o workload src/workload.c
bash src/build.sh                                   # rebuild initrd
seq 1 100 | xargs -P4 -I{} ./one2.sh bzImage.rng 1 13 1 1   # 100 identical hashes
```

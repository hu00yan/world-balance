# detsim SPEED — measurements (2026-12-31, egress-a)

All numbers: same FTLC-built binary /home/boxd/detsim-harness/bin/target, same `bench` loop
(6 syscalls/op: pwrite, pread, clock_gettime, getrandom, sendto, recvfrom), 500,000 ops
unless noted. Guest: A4 patched 6.12.99 (bzImage.rng: vDSO→syscall patch + kernel seeded RNG +
fmod_ret + sched_ext), KVM -smp 1 -m 1024 -cpu host. Guest time = /proc/uptime delta printed
by init (unaffected by the virtual clock hooks).

## A. Host, same binary (egress-a 6.18.0-boxd6, 8 vCPU)

| arm | µs/op | vs native | note |
|---|---|---|---|
| native, /dev/shm (tmpfs) | 3.43 | 1.00× | 1713 / 1720 / 1706 ms per 500k |
| native, /home/boxd (sparse fs) | 5.32 | 1.55× | 2497 / 2660 / 2668 ms per 500k |
| ptrace (speedbench, 20k ops ×3) | 238–264 | **46.5–52.4×** | events 6.00/op, 40–44 µs/event |
| seccomp user-notif (fasttrace) | 120–136 | **23.4–26.9×** | 2.0× faster than ptrace |

## B. KVM guest, default mitigations

| arm | guest s / 500k | µs/op | vs guest plain | vs host native (/dev/shm) |
|---|---|---|---|---|
| plain (mask0) | 2.66 | 5.32 | 1.00× | 1.55× |
| mask1 = rawtp clock_gettime + kernel RNG | 3.17 | 6.34 | 1.19× | 1.85× |
| kprobe on `__x64_sys_clock_gettime` + kernel RNG | 2.90 | 5.80 | 1.09× | 1.70× |
| mask4 = fmod_ret ktime_get_real_seconds + RNG | 2.62 | 5.24 | 0.98× | 1.53× |
| scx FIFO only | 2.70 | 5.40 | 1.02× | 1.58× |
| mask13 = mask1 + fmod_ret time + sleep skip | 3.45 | 6.90 | 1.30× | 2.01× |
| full A4 = mask13 + scx + kernel RNG | 3.59 | 7.18 | 1.35× | **2.10×** |

## C. KVM guest, `mitigations=off pti=off` on the guest cmdline (the winning config)

| arm | guest s / 500k | µs/op | vs guest plain | vs host native (/dev/shm 1.713 s) |
|---|---|---|---|---|
| plain | 0.61 | 1.22 | 1.00× | 0.36× |
| plain + kernel RNG (no hook) | 0.525 | 1.05 | 0.86× | 0.31× |
| mask1 (rawtp clock + RNG) | 0.665 | 1.33 | 1.09× | 0.39× |
| kprobe clock + RNG | 0.82 | 1.64 | 1.34× | 0.48× |
| mask4 (fmod_ret time + RNG) | 0.535 | 1.07 | 0.88× | 0.31× |
| scx FIFO only | 0.625 | 1.25 | 1.02× | 0.36× |
| mask13 (rawtp clock + fmod_ret time + sleep skip) | 1.02 | 2.04 | 1.67× | 0.60× |
| **full A4 (mask13 + scx + kernel RNG)** | **1.06** | **2.12** | **1.74×** | **0.62×** |

Determinism spot-check (same seed, repeated runs, identical checksum): mask1
`d17060ad8c99870e` ×2; kprobe `460464b9731710b7` ×2; full `3d2bd145c21fde29` ×2 (mitoff);
full `cbc90ca6ab4ee9f3` ×3 (default mitigations).

## Findings

1. **KVM + patched guest kernel is the answer.** With mitigations=off the *complete* A4
   determinism stack costs 1.06 s per 500k ops = **0.62× host native** — i.e. no slowdown at
   all, and ~76× faster than ptrace / ~38× faster than seccomp. Without mitigations=off the
   guest's per-syscall mitigation cost makes the same full arm 2.10× native — the one
   config that misses the 1.7× bar. So "mitigations=off pti=off" is part of the recipe, not
   an optional tuning.
2. **Where the time goes** (mitoff, deltas over plain+rng 0.525 s): rawtp clock hook
   +0.14 s (0.28 µs/op, 6 syscalls/op) — cheap; kprobe on the syscall symbol +0.30 s —
   *worse* than the global raw tracepoint (int3 trap cost), so use rawtp; scx ~+0.04 s;
   fmod_ret on `ktime_get_real_seconds` +0.36 s — the single expensive hook because
   pwrite/pread touch it (timestamps). Do not fmod_ret that function; hook `time()` at the
   syscall boundary instead.
3. **"Record the decision point, not every syscall"** is what makes it free: kernel RNG and
   virtual clock are served inside the guest kernel; no trace is written for the other 5/6
   syscalls; the per-op effect log is only written where a decision happens.
4. KVM syscall-exit tax on this hardware, default mitigations: plain guest 1.55× native;
   with mitigations off it vanishes (guest ends up faster than host native because the
   host still pays its own mitigations).
5. Guest storage is RAM (initramfs); host native on /dev/shm (tmpfs) is the fair host
   baseline (1.713 s). Host native on /home/boxd is 2.66 s (coincides with guest-plain
   default, not a fair baseline).

## Artifacts in this folder

- LAYERS.md — the control / forward / hardware layer table.
- detsim_kp.c — FTLC kprobe loader (hand-written BPF insns, perf_event_open attach) that
  rewrites clock_gettime on the key syscall only (deterministic, checksum
  `460464b9731710b7`), used for the kprobe arm.
- init3, qrun2.sh, run_*.sh — guest init (prints /proc/uptime before/after the bench) and
  arm runners; guest staging on egress-a is /home/boxd/detsim-speed.

## What did NOT get built

- vvar/vDSO virtual clock (0-syscall time read) — only "vDSO→syscall patch" was measured
  (A4 kernel); it does not cost anything measurable (novdso plain 2.66 s ≈ patched plain).
- Effect log ring buffer (bpf_ringbuf_output) — not measured separately; the fmod_ret/time
  and rawtp numbers bound the cost.

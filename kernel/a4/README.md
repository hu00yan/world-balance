# detsim A4 — whole-guest determinism integration

## What is integrated (one guest, one boot per run)

Guest kernel: egress-a `/home/boxd/detsimA4/bzImage.rng2` (6.12.99, TMR-1 build,
sha256 `21f350db54be1de033dcd21c2431628d3ce60a5d5b4e57a07477e88ab0d860fe`;
CONFIG_BPF_KPROBE_OVERRIDE=y added on top of `bzImage.rng`), built with:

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
5. **Timer / interrupt effect layer (TMR-1, 2027-01-01)**: kprobe +
   `bpf_override_return(0)` on `__x64_sys_clock_nanosleep` and
   `__x64_sys_nanosleep` (mask bit 8). Skips the real hrtimer sleep AND returns 0,
   AND advances the shared virtual clock map `mctr`: relative sleeps add
   `ceil(ns/1e6)` ticks, `clock_nanosleep(TIMER_ABSTIME)` advances to the deadline
   (max(cur, deadline)). Required kernel config `CONFIG_BPF_KPROBE_OVERRIDE=y`.
   Mask bit 16 is a test-only knob: skip without advancing (old behaviour) — the
   TTL workload then fails (`TTL ok=0`, loop guard hit), proving the advance is
   load-bearing. Real APIC/hrtimer interrupts still fire, but with sched_ext
   `SCX_SLICE_INF` and no real sleep durations they do not alter observable order.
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

Boot: `bash src/run3.sh bzImage.rng2 <seed> 13 1 1 <workload|workload_ttl> 1`
(cmdline `ds.seed=<seed> ds.mask=13 ds.scx=1 detsim_rng.seed=<seed>`,
`-smp 1 -m 1024 -enable-kvm -cpu host`). One full run ≈ 3–4 s.
Mask bits: 1=clock rawtp, 2=rand rawtp (unused in mask 13), 4=fmod_ret time,
8=kprobe timer sleep skip + virtual clock advance (16=skip without advance, test knob).
TTL workload: `src/workload_ttl.c` (`ds.wl=workload_ttl`): relative clock_nanosleep
100 ms loop until a 60 s virtual deadline, relative nanosleep(250 ms), and absolute
clock_nanosleep(TIMER_ABSTIME, now+1.5 s); prints
`TTL ok=1 loops=595 bad=0 ns_ok=1 abs_ok=1 hash=...`.

## Fault-event engine (v1.0 FLT-1/2/3/4/5/6 in the kernel lane, 2027-01-01)

Seed plan file (subset of the shared grammar) is passed on the cmdline as
`ds.fault=<name-in-initrd>` and to the loader as `detsim_eff <seed> <mask> [seedfile] -- cmd`.

Hooks (all FTLC/hand-written BPF, no clang/libbpf):
- **raw tracepoint `sys_enter` (`fault_enter` program)**: filters current comm
  prefix `workload`, increments the per-run sequence counter (`mseq` map = ptrace
  `S->seq`: one per syscall of the workload), reads syscall args from `pt_regs`,
  then walks up to 32 event records in the `mfault` array map:
  - `window = seq >= at && (until == 0 || seq < until)` (same as `fc_window_active`);
  - `pct` draws use the exact `fault_core.h` rule: FNV-1a over
    `seed_le64 || seq_le64` (basis `0xcbf29ce484222325`, prime `0x100000001b3`)
    `% 100 < pct` (`fc_pct_fires`); `count` uses `fc_count_allows`;
  - `clock.jump`: once when `seq >= at`, adds `ms` ticks to the shared virtual
    clock map `mctr` (clock_gettime/gettimeofday shift; clock is ticks=1 ms);
  - `net.delay`: on sockio (44/45/46/47), last active event wins, adds `ms` to
    `mctr` once at the end of the entering syscall;
  - `net.loss`: on sockio, pct draw; on loss sets per-tid decision `act=1`,
    `ret = a2` for `sendto`, `0` for `sendmsg`, `-11` (EAGAIN) otherwise;
  - `disk.errno`: first matching event: ops bitmask (write/pwrite=1,
    fsync/fdatasync/fsync_range=2, open/openat=4, read/pread=8), count, pct,
    stdio fd 0-2 skip, sets `ret = -errno`, increments fired;
  - `proc.pause` (actor 0): `seq = until` in `mseq` (same sequence-gap semantics
    as the ptrace tracer's deterministic pause);
  - `proc.kill` (actor 0): `bpf_send_signal(signal)` (default SIGKILL=9), count;
  - per-tid decision is written to the `mact` hash map as `{act, ret}` (0/0
    cleared on every workload syscall).
- **fmod_ret (`BPF_PROG_TYPE_TRACING`, MODIFY_RETURN) per syscall target** on
  `__x64_sys_read/write/pread64/pwrite64/fsync/fdatasync/open/openat/sendto/recvfrom/sendmsg/recvmsg`:
  looks up `mact`; `act==1` returns `ret` (the trampoline skips the original body
  and the syscall returns that value — e.g. -EIO/-EAGAIN/fake sendto length);
  `act==0` returns 0 so the real syscall runs.
- kprobe + `bpf_override_return(0)` remains for the sleep effect only.

Verification (`src/workload_faults.c`, `results/out3_faults.txt`, 3 boots/arm):
| arm | hash (same all runs) | observable |
|---|---|---|
| no fault (`-`) | `79ea808ed2624e03` | unchanged baseline (also equals running without `ds.fault`) |
| `clock.jump at=1 ms=5000` | `2bbdc94df3bbb079` | t0 shifted `1700001000 -> 1700001005` |
| `disk.errno at=1 errno=EIO ops=15 count=0` | `1a87f8e9233be092` | `open=-1` (EIO), no fd side effect |
| `net.loss at=1 pct=100` | `dd67ba34c4fed3dc` | sendto returns len 5 (dropped), recvfrom -1 (EAGAIN) |
| `proc.pause at=2 actor=0 until=6` | `79ea808ed2624e03` | completes, seq gap applied |
| `all.seed` (jump+disk+loss+pause) | `8b7188ca203f3a57` | t0 +5 s, open=-1, recv=-1 |
| `proc.kill at=2 actor=0 count=1 signal=SIGKILL` | status 9 (SIGKILL) | workload killed at seq 2 |


These fault-arm hashes are from the current egress-a toolchain/kernel build; rebuilds can change them. The no-fault baseline hashes `ccaf76fe843c8580` and TTL `162380f3d28e8884` stay pinned separately.

`fault_core.h` differential: pct sweep with `net.loss at=1 pct=<5..90>` on
seed=1/seed=2 flips loss-on-recv at pct 10 (seed 1) and pct 50 (seed 2), matching
`fc_roll(1,11)=7` and `fc_roll(2,11)=44` (the recvfrom hit is seq 11).
Main workload (`ccaf76fe843c8580`) and TTL (`162380f3d28e8884`) hashes are
unchanged when no fault file is given.

Kernel-lane limits (honest gaps): `path=` glob filter is refused with a warning
(event skipped); `fsync_range` is not on the kernel's error-injection list;
`net.loss` on `sendmsg` cannot return 0 via fmod_ret (0 means run original), so
that one case falls through; `clock.jump` shifts clock_gettime/gettimeofday
(`mctr`) but not the separate `time()` counter (`mtime`), and negative jumps are
not supported; `proc.kill`/`proc.pause` only target actor 0 (root, single comm
"workload" domain); `proc.pause` is a sequence skip, not a real stop; engine
covers ≤32 events; `sched.pick`/`effect.*` lines are skipped.

## Acceptance results (TMR-1 re-measure, egress-a 2027-01-01, bzImage.rng2)

| arm | runs | distinct hashes | result |
|---|---|---|---|
| main workload, seed=1 (mask 13, scx 1, kernel rng) | 100 | **1** (`ccaf76fe843c8580`) | PASS |
| main workload, seed=2 | 20 | **1** (`7324d7c671fed1c5`) | seed changes result |
| TTL workload, seed=1 | 100 | **1** (`TTL ok=1 loops=595 ... hash=162380f3d28e8884`) | PASS |
| TTL workload, seed=2 | 20 | **1** (`TTL ok=1 loops=595 ... hash=a10eb6fe43382b10`) | seed changes result |
| TTL, skip WITHOUT advance (mask 21 test knob) | 1 | `TTL ok=0 loops=10000` (guard hit) | advance is load-bearing |
| remove vDSO patch (`bzImage.novdso2`) | 10 + 4 spaced | 4 + 4 | nondeterministic |
| remove eBPF clock rewrite (mask 12) | 10 | 10 | nondeterministic |
| remove kernel RNG (`detsim_rng.seed` omitted) | 10 | 10 | nondeterministic |
| remove fmod_ret time (mask 9) | 10 + 4 spaced | 4 + 4 | nondeterministic |
| remove timer effect (mask 5) | 10 | 10 | nondeterministic |
| remove sched_ext (scx 0) | 10 | 9 | nondeterministic |

Raw files: `results/out2_*.txt`. The TMR-1 change (sleep advances the virtual
clock) changes the main-workload hash vs the pre-TMR-1 build (`7b723751aa86c9b5`
was the gettimeofday-hook build without sleep advance; arm64 parity hashes refer
to that pre-TMR-1 workload). Earlier eBPF-getrandom variant (mask 15) was
`f5b8531da5960292` (pre-TMR-1).

## Files

- `src/detsim_eff.c` — unified FTLC eBPF loader (clock rewrite, getrandom
  rewrite, fmod_ret time, fmod_ret sleep-skip; `--` command wrapper).
- `src/workload.c`, `src/workload_ttl.c`, `src/init`, `src/build.sh` — workloads,
  initrd init (supports `ds.wl=`), build.
- `src/run1.sh`, `src/run2.sh`, `src/run3.sh`, `src/one.sh`, `src/one2.sh`,
  `src/one3.sh` — guest runner scripts (`run3.sh` adds `detsim_rng.seed` and `ds.wl`).
- `results/out_gtod_s1_100.txt`, `out_gtod_s2_20.txt`, `out_gtod_abl_*.txt` —
  current acceptance (2027-01-01, includes `gettimeofday`); `out_rng_s1_100.txt`,
  `out_rng_s2_20.txt`, `out_full100.txt` (eBPF-rand variant), `out_arm_*.txt` —
  earlier 2026-12-31 runs (before `gettimeofday` was folded in).

Reproduce from egress-a:
```bash
cd /home/boxd/detsimA4
~/ftlc -O2 -o detsim_eff src/detsim_eff.c
~/ftlc -O2 -pthread -o workload src/workload.c
~/ftlc -O2 -pthread -o workload_ttl src/workload_ttl.c
bash src/build.sh                                   # rebuild initrd
seq 1 100 | xargs -P4 -I{} ./one3.sh bzImage.rng2 1 13 1 1 workload       # 100 identical
seq 1 100 | xargs -P4 -I{} ./one3.sh bzImage.rng2 1 13 1 1 workload_ttl   # 100 identical TTL
```

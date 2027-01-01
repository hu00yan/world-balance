# arm64 ↔ x86 determinism parity (measured 2026-12-31 / 2027-01-01)

Comparison of the deterministic guest stack on the `arm64` branch
(`kernel/arm64/`, QEMU `-M virt -accel hvf` on Apple Silicon, Linux 6.12.99)
against `main` (`kernel/a4/` on KVM, same 6.12.99 source). Every cell is backed
by a measured result in `kernel/arm64/results/` or `kernel/a4/results/`; "—"
means not implemented on that side.

## Capability table

| capability | x86 `main` (KVM, A4) | arm64 (`kernel/arm64`, HVF) | parity |
|---|---|---|---|
| guest kernel | self-built Linux 6.12.99 | same source + arch patches, 6.12.99 | = |
| vDSO bypass | kernel patch `arch_vdso_clocksource_ok()→false`; `__vdso_time` → `clock_gettime_fallback` | `arm_arch_timer.c` `vdso_default = VDSO_CLOCKMODE_NONE`; `vgetrandom.c` always `getrandom_syscall()` (arm64 CHACHA vDSO removed) | both via kernel patch, different mechanism |
| vDSO user read | TSC readable; glibc falls back after patch | `CNTVCT_EL0` readable at EL0, not eBPF-hookable → patch required | same outcome |
| `clock_gettime(2)` | raw tp `sys_enter/sys_exit`, nr 228, hand-written BPF | raw tp `sys_exit`, nr 113, `pt_regs` arg (x1 at +8) | = |
| `gettimeofday(2)` | **hooked** (nr 96, pointer saved at `sys_enter` from `di`; writes `timeval` `(sec, usec)` on the shared virtual clock; glibc consumer verified) | **hooked** (nr 169, pointer from `orig_x0` at +272); glibc + raw syscall verified | = (x86 gap closed 2027-01-01) |
| `time()` | fmod_ret `__x64_sys_time` | fmod_ret `__arm64_sys_times` (arm64 has no `time` syscall; nr 153 is `times`) | = (different syscall) |
| `clock_nanosleep`/`nanosleep` skip (TMR-1) | kprobe + `bpf_override_return(0)` + virtual clock advance (relative `ceil(ns/1e6)` ticks, absolute to deadline) | same kprobe + override + advance, arch pt_regs offsets re-derived (`x0` at kprobe ctx +0 → syscall pt_regs; clock_nanosleep flags regs[1], rqtp regs[2]; nanosleep rqtp regs[0]) | = (same hashes: main `ccaf76fe843c8580`, TTL `162380f3d28e8884`) |
| kernel RNG patch | `apply_rng_patch.cpp` (per-task SplitMix64, `detsim_rng.seed=`) | same script unchanged | = |
| eBPF `getrandom` hook | raw tp nr 318, mask bit 2, 100/100 | raw tp nr 278, mask bit 2, **fixed** (buffer is in x0, read from `orig_x0`), 10/10 with kernel RNG off | = |
| sched_ext FIFO (single DSQ) | `detsched.bpf.c` + E2 raw loader; `-smp 1` | `detsched.bpf.c` + C libbpf loader; `-smp 1` | = |
| sched_ext seeded buckets (4 vCPU) | `detsched2.bpf.c` (handoff `ARM2`, not yet merged to `main`) | `detsched2.bpf.c`, verified in this change: 100/100, seeds 2–4 differ, CFS nondeterministic, identical order hash to x86 | = |
| A4 integration acceptance (TMR-1) | 100/100 `ccaf76fe843c8580` (seed 1), seed2 20/20 `7324d7c671fed1c5`; TTL 100/100 `162380f3d28e8884` (seed 1), 20/20 `a10eb6fe43382b10` (seed2) | 100/100 `ccaf76fe843c8580` (seed 1), seed2 20/20 `7324d7c671fed1c5`; TTL 100/100 `162380f3d28e8884` (seed 1), 20/20 `a10eb6fe43382b10` (seed2); mask 21 skip-without-advance `TTL ok=0 loops=10000` | = (same hash on both arches) |
| QEMU TCG + `-icount` virtual time | lane B, measured 1.7× | — | **missing** (HVF has no icount) |
| QEMU record/replay + `savevm/loadvm` | patched QEMU 8.2.2, H_record==H0==H1==H2 | — | **missing** |
| eBPFOS 7.1.8 kernel components | clock + vvar `clock_mode=0` component, scope publish/rollback (detsim G) | — (x86-64 only image) | **missing** |
| speed vs native | 0.62× full stack / 0.39× light, KVM + `mitigations=off` | **0.61× full stack / 0.66× light** (combined clock+gtod+getrandom op, medians of 3: full 691.9 ns, light 752.7 ns, host 1138.4 ns; per-op full/host: clock 0.69×, gtod 0.72×, getrandom 0.50×); QEMU HVF 6.12.99 `-smp 1`; host baseline = OrbStack Ubuntu 7.2.12 arm64 (no `/dev/kvm`; HVF is the only accelerator) | measured, no slowdown |
| formal (Lean effect model, seed/hash C=Python) | present | inherited from `main` (arch-independent) | = |
| harness (ptrace/seccomp, oracle, covloop, `wb`) | present | inherited from `main` | = |
| SMP record/replay | unsolved (APIC IRQ mismatch) | — | both open |
| ASLR/PID/network/timerfd effects | not hooked | not hooked | = |

## TMR-1 sync on arm64 (2027-01-01, main `c358271`)

Ported the x86 TMR-1 sleep-advance semantics to `kernel/arm64/src/detsim_eff_arm64.c`:
mask bit 8 now attaches kprobes on `__arm64_sys_clock_nanosleep` and
`__arm64_sys_nanosleep` with `bpf_override_return(0)` and advances the shared
virtual clock map `mctr` (relative `ceil(ns/1e6)` ticks, absolute to deadline),
matching x86 exactly; mask bit 16 is the skip-without-advance negative knob.
Kernel config adds `CONFIG_BPF_KPROBE_OVERRIDE=y` (+ `KPROBE_EVENTS`, `PERF_EVENTS`).
`kernel/arm64/src/workload_ttl.c` is the TTL-expiry workload. Measured on arm64
(QEMU HVF, 6.12.99, `-smp 1`, mode 2 default at single vCPU):

| arm | runs | distinct | result |
|---|---:|---:|---|
| main workload, seed=1 (mask 13, scx 1, kernel rng) | 100 | 1 (`ccaf76fe843c8580`) | PASS |
| main workload, seed=2 | 20 | 1 (`7324d7c671fed1c5`) | PASS |
| TTL workload, seed=1 | 100 | 1 (`ok=1 loops=595 hash=162380f3d28e8884`) | PASS |
| TTL workload, seed=2 | 20 | 1 (`ok=1 loops=595 hash=a10eb6fe43382b10`) | PASS |
| TTL, skip WITHOUT advance (mask 21) | 1 | `TTL ok=0 loops=10000` | advance load-bearing |

All hashes are byte-identical to the x86 TMR-1 numbers in
`kernel/a4/results/out2_*.txt` (cross-arch parity holds after TMR-1).
Raw results: `kernel/arm64/results/out2_*.txt`.

## What this change fixed on x86 (`main`)

`gettimeofday(2)` (nr 96) was not hooked by the x86 A4 eBPF clock program: only
syscall 228 was rewritten, and the gap stayed invisible because the old workload
consumer (`busybox date` → `time()`) went through the vDSO-patch/time syscall path.
Added to `kernel/a4/src/detsim_eff.c` (mask bit 1):

- `sys_enter`: for 228 save `si`, for 96 save `di` into the same pointer map.
- `sys_exit`: a second branch for 96 writes `struct timeval` `(sec, usec)` from the
  same virtual-clock counter — `sec = 1700000000 + (seed*1e6+n)/1000`,
  `usec = (n%1000)*1000` (the 228 branch writes `timespec` nsec instead).
- Test case: `kernel/a4/src/workload.c` now calls glibc `gettimeofday` in every
  iteration and folds `tv_sec/tv_usec` into the record hash; `REC0` prints `gtod=`.

Measured on egress-a (2027-01-01, `kernel/a4/results/out_gtod_*.txt`):

| arm | runs | distinct hashes | result |
|---|---:|---:|---|
| full integration, seed=1 (mask 13, scx 1, kernel rng) | 100 | **1** (`ccaf76fe843c8580`) | PASS |
| full integration, seed=2 | 20 | **1** (`7324d7c671fed1c5`) | PASS (same as arm64) |
| remove eBPF clock rewrite (mask 12, drops 228+96) | 10 | 10 | nondeterministic |
| remove kernel RNG | 10 | 10 | nondeterministic |
| remove fmod_ret time (mask 9) | 10 | 2 | nondeterministic |
| remove timer effect (mask 5) | 10 | 10 | nondeterministic |
| remove sched_ext (scx 0) | 10 | 10 | nondeterministic |
| remove vDSO patch (rebuilt `bzImage.novdso2`) | 10 | 2 | nondeterministic |

The previous `bzImage.novdso` on egress-a still contained the vDSO patch (10/10
identical, a false pass), so the ablation kernel was rebuilt from the reverted
two files for this run.

## What this change fixed on arm64

1. **`gettimeofday` hook** (`detsim_eff_arm64.c`). The existing nr-169 branch read
   the user pointer from `pt_regs.regs[0]`, but at `sys_exit` x0 holds the return
   value; arm64 saves the entry x0 in `pt_regs.orig_x0` (+272). The hook now reads
   `orig_x0`, scales the second field as `tv_usec` (not ns) for 169, and glibc's
   `gettimeofday` + the raw syscall both return virtual time. The workload now
   folds `gettimeofday` into the record hash and the glibc consumer (`/t_gtod`)
   calls `gettimeofday` instead of `clock_gettime`.
2. **eBPF `getrandom` hook** had the same x0-at-exit bug (buffer pointer replaced
   by bytes-written); fixed via `orig_x0`. Mask 15 with kernel RNG off:
   10/10 `672fb197b9500d34`.
3. **arm64 sched_ext on >1 vCPU**. `detsched.bpf.c` (single DSQ) starves kworkers
   on SMP. Ported `detsched2.bpf.c` (non-target tasks → `SCX_DSQ_LOCAL`, seeded
   4-bucket round-robin, `SCX_SLICE_INF`) and the 14-thread concurrent workload
   (`workload_mt.c`, FTLC) to arm64. Measured on 4 vCPUs (`-smp 4`):

   | arm | runs | distinct | result |
   |---|---:|---:|---|
   | mode 2 (seeded buckets), seed 1 | 100 | 1 (`e26f6da95af64123` post-TMR-1, oh `37788dc3beda20f5`) | PASS; x86 TMR-1 rerun 5/5 identical (`e26f6da95af64123` / oh `37788dc3beda20f5`) |
   | mode 2, seed 2 / 3 / 4 | 8 each | 1 each | PASS, all differ |
   | mode 0 (plain FIFO) | 8 | 1 (`8c9411e08cd7d5e3`) | PASS |
   | CFS (`scx=0`) | 12 | 5 digests | nondeterministic |
   | mode 2, `-smp 2` | 20 | 1 (`0fef531616f375d4`, same `oh`) | PASS |
   | mask 12 (no clock hook) / rng 0 | 4 each | 4 each | ablations hold |

   The **order hash `oh` is byte-identical to the x86 ARM2 numbers** for every
   seed and mode (seed1 `37788dc3beda20f5`, seed2 `fbb21a5c09de020f`, seed3
   `2f21d0d59c2ec689`, seed4 `fa2ed2d28d0a8825`, mode0 `40e34880c88e90a3`), so the
   scheduler produces the same interleaving on both architectures; only values
   that depend on the arch-specific clock/random streams differ.
   arm64 mode 1 (LIFO) gave 3 distinct digests in 8 runs (x86: 8/8 distinct);
   mode 1 remains rejected either way.
4. Initramfs `init` picks `/workload` or `/workload_mt` from `ds.wl=`, and only
   wraps `scxrun` in `taskset -c 1-3` when a second CPU exists (so `-smp 1` works
   with the new scheduler too).

## x86 MT after TMR-1 (2027-01-01)

Re-ran the x86 A4 KVM MT lane (`bzImage.rng2`, `detsched2` mode 2, `-smp 4`,
seed 1) with the current shared `workload_mt.c` (portable: arm64 uses
`times(2)` via `__arm64_sys_times`, x86 uses `time(2)` with `SYS_time 201`).
5/5 runs: `TRACE n=168 hash=e26f6da95af64123 oh=37788dc3beda20f5
ord=ADAAAAAACAADBBABAAAADAAAABACADBA m=64 f=32 acc=577 rh=804094be386dd218`
— identical to the arm64 post-TMR-1 100/100 result. The shared sources are in
`kernel/a4/src/{detsched2.bpf.c,workload_mt.c}` and
`kernel/arm64/src/{detsched2.bpf.c,workload_mt.c}`. Raw: `kernel/arm64/results/out2_mt_x86_tmr1.txt`.

## Full-trace cross-arch parity (same source, x86 + arm64)

`kernel/arm64/src/parity_workload.c` is one source file compiled with FTLC for
x86_64 (egress-a, `~/ftlc`) and arm64 (`ftlc-a64-linux`), using only interfaces
hooked identically on both kernel routes: `clock_gettime` (MONOTONIC + REALTIME,
via libc/vDSO fallback), `gettimeofday` (libc + raw + `/t_gtod` consumer),
`getrandom(8)`, relative `clock_nanosleep`/`nanosleep`, scheduler order, and a
`/t_gtod` fork/exec consumer. It prints a full **event-output trace hash**
(`hash`, over every field of all 96 records + post-loop sleep/clock + consumer),
per-event-type hashes (`h_order`, `h_clock`, `h_gtod`, `h_rand`, `h_sleep`,
`h_cons`) and PREC0.

| trace / category | x86 A4 (`bzImage.rng2`, KVM) | arm64 (QEMU HVF, 6.12.99) | equal? |
|---|---|---:|---|
| full trace hash, seed=1 (10 runs each) | 10/10 `69e27bee710b00d1` | 10/10 `69e27bee710b00d1` | **=** |
| full trace hash, seed=2 (3 runs each) | 3/3 `e64a1c6bb6130ce8` | 3/3 `e64a1c6bb6130ce8` | **=** |
| `h_order` | `33dc25bc885c5983` | `33dc25bc885c5983` | = |
| `h_clock` | `10aa64c5261b90be` | `10aa64c5261b90be` | = |
| `h_gtod` | `ee4f3cb615682e96` | `ee4f3cb615682e96` | = |
| `h_rand` | `51320b3f9618ed25` | `51320b3f9618ed25` | = |
| `h_sleep` | `1240fc0637ce474d` | `1240fc0637ce474d` | = |
| `h_cons` (`/t_gtod` consumer) | `ea6c518e0447cc89` | `ea6c518e0447cc89` | = |
| PREC0 | `mono=1700001000.001 real=...002 gtod=...003 rnd=35f4387a6ddd8fbd` | same | = |

So the cross-arch claim extends from the schedule-order hash to the complete
event-output trace: **same hash on x86_64 and arm64** for this workload, same
seed. Raw runs: `kernel/arm64/results/parity_{x86,arm64}_runs.txt`.

### What differs mechanically but does not affect the trace

- **Syscall numbers**: clock_gettime 228/113, gettimeofday 96/169, getrandom
  318/278, clock_nanosleep 230/115, nanosleep 35/101. Each route hooks its own
  numbers; the values written are identical (same `1700000000 + tick` clock,
  same SplitMix64 RNG stream, same sleep advance).
- **vDSO mechanism**: x86 `arch_vdso_clocksource_ok()→false` + `__vdso_time`
  fallback; arm64 `VDSO_CLOCKMODE_NONE` + `vgetrandom` syscall fallback (arm64
  vDSO reads CNTVCT_EL0 at EL0, not hookable). Both land on the hooked syscalls
  with identical values.
- **Scheduler**: x86 uses single-DSQ FIFO; arm64 uses `detsched2` mode 2 on
  `-smp 1`; the resulting interleaving (`h_order`) is identical.
- **Compiler**: x86 `~/ftlc`, arm64 `ftlc-a64-linux`; same source, same
  emitted trace values.

### Known difference surface (excluded from the parity workload)

- **`time()` / `times()`**: x86 has the legacy `time` syscall and hooks it via
  fmod_ret on `ktime_get_real_seconds` / `__x64_sys_time`; arm64 has no `time`
  syscall, so it hooks `__arm64_sys_times` and a workload calling libc `time()`
  directly (which on arm64 goes through glibc's own time/gettimeofday path)
  can differ. The parity workload avoids this surface.
- Any syscall not hooked by both routes (timerfd/POSIX timers, per-CPU/compat
  paths, filesystem/stat/pid outputs, address-space layout) is outside the
  cross-arch trace-equality claim.

## N-14 closure: arm64 probe + speed + surface matrix (2027-01-01)

**All-surface probe** (`kernel/arm64/src/probe_arm64.c`, FTLC, full stack
mask 13 + scx 1 + kernel RNG seed 1): `PROBE_SUMMARY fails=0 hash=6953b630f28f126b`
— 11/11 PASS:

| surface | measured (arm64 full stack) |
|---|---|
| `clock_gettime` MONOTONIC / REALTIME / BOOTTIME / MONOTONIC_RAW | `1700001000.000/001/002/003` (all virtual, monotone) |
| `gettimeofday` | `1700001000.004000` |
| `times(2)` (fmod_ret `__arm64_sys_times`) | returns `1700001000` |
| `getrandom` lengths 1,7,8,15,16,33 | exact requested lengths |
| `getentropy(16)` | PASS |
| `nanosleep` relative 250 ms | clock advanced 0.005 → 0.256 (+251 ms) |
| `clock_nanosleep` relative 100 ms | PASS (advanced) |
| `clock_nanosleep` TIMER_ABSTIME now+1.5 s | after == deadline `1700001001.859` |
| `time()` | not a syscall on arm64 (harmonic surface is `times(2)`) |

**Speed** (`kernel/arm64/src/arm64_bench.c`, FTLC, CNTVCT_EL0 self-timing,
200k ops, 3 runs, medians, ns/op):

| arm | clock_gettime | gettimeofday | getrandom(8) | combined (3 syscalls) |
|---|---:|---:|---:|---:|
| host native (OrbStack Ubuntu 7.2.12 arm64) | 385.4 | 310.1 | 412.7 | 1138.4 |
| guest QEMU HVF 6.12.99, light (mask 1) | 265.8 | 280.9 | 236.0 | 752.7 (0.66×) |
| guest QEMU HVF 6.12.99, full stack (mask 13 + scx + RNG) | 264.5 | 224.1 | 207.4 | 691.9 (0.61×) |

No slowdown versus the host baseline (same shape as x86's 0.62×). KVM is not
available on arm64 here (`/dev/kvm` absent in OrbStack; QEMU HVF is the
accelerator, boot ≈ 0.3 s, run ≈ 0.8 s).

**eBPFOS 7.1.8 components**: not available for arm64 — the 7.1.8 image and
component layer are x86_64-only (spec §3.4); no arm64 build exists, so this row
stays missing by design and is excluded from arm64 claims.

**Measured anchors on current `main` (post-TMR-1)**: A4 main 100/100
`ccaf76fe843c8580`; seed 2 20/20 `7324d7c671fed1c5`; TTL 100/100
`162380f3d28e8884`; MT mode 2 (4 vCPU) 100/100 `e26f6da95af64123` with order
hash `37788dc3beda20f5` (unchanged); full-trace parity 10/10
`69e27bee710b00d1` (seed 1).

## Kernel fault-event engine on arm64 (2027-01-01)

Ported the x86 A4 kernel fault engine (`2034bfd`) to the arm64 loader
(`ds.fault=<seedfile>`, raw tracepoint `sys_enter` seq counter + `fmod_ret`
overrides on `__arm64_sys_*`, same `shared/fault_core.h` pct/count/window
decisions). arm64 specifics: pt_regs arg offsets regs[0..2] at +0/+8/+16;
asm-generic syscall numbers (read 63, write 64, pread64 67, pwrite64 68, fsync
82, fdatasync 83, openat 56, sendto 206, recvfrom 207, sendmsg 211, recvmsg
212); no `open` (only openat) and no `fsync_range` syscall; verifier log
disabled for the large fault program.

| arm (seed 1, full stack) | arm64 | x86 (re-measured) | observable |
|---|---|---|---|
| no fault (`-`) | `1ff080d307db2d5c` | same | baseline |
| `clock.jump at=1 ms=5000` | `0ed263fcd7f4bd5e` | same | t0 → 1700001005 |
| `disk.errno at=1 errno=EIO ops=15 count=0` | `f79b4dd74467f35d` | same | open=-1 |
| `net.loss at=1 pct=100` | `3b022c10b087886b` | same | recv=-1 |
| `proc.pause at=2 actor=0 until=6` | `1ff080d307db2d5c` | same | completes |
| `all.seed` (jump+disk+loss+pause) | `b290ffd70b49b128` | same | t0 +5 s, open=-1, recv=-1 |
| `proc.kill at=2 actor=0 count=1 signal=SIGKILL` | status 9 | status 9 | killed |

2/2 identical per arm on arm64; no-fault main workload `ccaf76fe843c8580` and
TTL `162380f3d28e8884` unchanged.

arm64-specific notes / still not possible (same as x86 limits): `path=` filter
refused (event skipped); `fsync_range` absent on arm64 (openat instead of open);
`net.loss` sendmsg cannot return 0 via fmod_ret (falls through); negative
`clock.jump` unsupported; `clock.jump` shifts clock_gettime/gettimeofday but not
the separate `times()` counter; actor other than 0 not targeted; ≤32 events;
`sched.pick`/`effect.*` skipped. One cross-arch note discovered during porting:
the arm64 vs x86 FTLC runtimes consume a different number of RNG words in the
main task before `main`, so `workload_faults.c` now takes its random word in a
fresh thread (thread streams match across arches; both lanes re-measured).

## v1.1 feature parity audit on arm64 (2027-01-01)

Ran each recent v1.1 feature on arm64 (OrbStack Ubuntu aarch64, `wb` built
with `ftlc-a64-linux`; full log `kernel/arm64/results/v11_audit_arm64.txt`):

| feature | arm64 result | where it runs |
|---|---|---|
| seed v1.1 `pct=` / `path=` / `until=` / `proc.kill` / `proc.pause` | **works** — `wb seed show/hash/check` parses all of them (`v11.seed`: hash `241e3193ba64bec4`, 5 events; `show` lists pct/path/until/proc.kill/proc.pause) | userspace `wb seed` (arch-independent, arm64 build OK) |
| oracle invariants | **works** — oracle workloads built with FTLC on arm64: clean `logq`/`kvd2i_m0` fire 0 invariants, mutant `kvd2i_m1` fires `durability` (1) | userspace oracle library (arch-independent) |
| `wb multi` lockstep (sim) | **works** — 2 nodes, steps=8876 sent=6548 delivered=5228 dropped=1319; per-node fnv1a `2810bab018689fd7` / `f81db6aaf030fe58` | Go `cluster/bin/multid` (built on arm64 with Go 1.24.2) |
| `wb multi` lockstep (socket) | **works** — identical per-node hashes `2810bab018689fd7` / `f81db6aaf030fe58` and counters to sim | userspace socket lockstep |
| `wb multi --arm verify` (QEMU single-process vs socket) | **not on arm64** — needs x86_64 QEMU + amd64 `vmlinuz-virt` (x86-only arm) | x86_64 QEMU |
| `clock.jump` / `net.delay` virtual advance, `disk.errno`/`net.loss` `pct`/`path`/`until`, `proc.kill`/`proc.pause` **effects in the kernel lane** | **works** (ported 2027-01-01): `ds.fault=<file>` raw-tp sys_enter + fmod_ret on `__arm64_sys_*`; hashes identical to x86 for every fault arm (below) | kernel lane both arches |
| `wb doctor` on arm64 | platform FAIL by design (ptrace tracer Linux x86_64 only); kernel caps btf/tracefs OK | expected |

Summary: all arm64-applicable v1.1 user-space features run on arm64; the two
items that do not are arch-exclusive by design (`wb multi --arm verify` is
x86 QEMU) or not yet present in the kernel lane on *either* architecture
(fault-effect engine), so arm64 ↔ x86 A4 parity is preserved.

## Not carried over (still missing on arm64)

- QEMU TCG + `-icount` lane, patched-QEMU record/replay and `savevm/loadvm`
  snapshot/time-travel (HVF does not support them; would need an arm64 QEMU port
  or TCG slow path).
- eBPFOS 7.1.8 component layer (x86-64 kernel image only).
- Speed numbers vs host native.

## Reproduce

```bash
# inside OrbStack (arm64 Linux): rebuild the loader, workload, BPF and initrd
cd ~/arm/ws
~/arm/ftlc-a64-linux -O2 -o detsim_eff detsim_eff_arm64.c
~/arm/ftlc-a64-linux -O2 -pthread -o workload_mt workload_mt.c
clang-18 -g -O2 -target bpf -D__TARGET_ARCH_arm64 -I. \
  -I~/arm/linux-6.12.99/tools/sched_ext/include -I~/arm/linux-6.12.99/tools/lib/bpf \
  -I~/arm/linux-6.12.99/tools/include -c detsched2.bpf.c -o detsched.bpf.o
bash build_initrd.sh

# on the Mac: run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
./run.sh 1 13 1 1 1 0 workload                   # A4 workload, 100/100 ccaf76fe843c8580
seq 1 100 | xargs -P2 -I{} ./run.sh 1 13 1 1 4 2 workload_mt   # 100/100 0b7b1e31c631ef1f

# on egress-a (x86 KVM, /home/boxd/detsimA4):
cd /home/boxd/detsimA4 && bash src/build.sh
bash run2.sh bzImage.rng 1 13 1 1 1         # A4 workload incl. gettimeofday
seq 1 100 | xargs -P6 -I{} bash run2.sh bzImage.rng 1 13 1 1 1   # 100/100 ccaf76fe843c8580
```

## Formal cross-arch parity (N-3, `formal/ArchParity.lean`)

`formal/ArchParity.lean` models both architecture wrappers and proves their
visible semantics coincide under the same contracts (`ClockContract`,
`RandContract`):

- clock: `clock_gettime` and `gettimeofday` return the same `timespec` /
  `timeval` values on both routes; `cross_arch_clock_contract` proves both
  wrappers satisfy `ClockContract` (`vclock_contract`);
- sleep-skip: relative and absolute tick advances are identical
  (`sleep_advance_x86_eq_arm64`), monotone, 100 ms → exactly 100 ticks;
- RNG: both `getrandom` wrappers and per-task fills return identical bytes
  and satisfy `RandContract` (`cross_arch_rng_contract`, `cross_arch_task_rng`);
- scheduler: FIFO and seeded-bucket dispatch orders are identical on both
  architectures (`fifo_order_both`, `sched_order_x86_eq_arm64`);
- syscall numbers differ and that is unobservable
  (`hook_nr_x86_ne_arm64`).

**Claim layer.** Equality is at the visible-value layer (values written or
returned to the workload, and dispatch order), not at instruction/register/
pointer level (`pt_regs` offsets and vDSO mechanisms differ).

**Claim scope.** Covered hooks: `clock_gettime` (228/113), `gettimeofday`
(96/169), `getrandom` (318/278), `clock_nanosleep` (230/115), `nanosleep`
(35/101), and the scheduler (FIFO and `detsched2` mode 2). Excluded:
`time()`/`times()` (`__x64_sys_time` 201 vs `__arm64_sys_times` 153 — a
different interface), plus any surface not hooked by both routes (timerfd/
POSIX timers, compat/per-CPU paths, filesystem/stat/pid/ASLR outputs).
Theorem `cross_arch_visible_equality` states the covered equality and
`time_surface_not_covered` records the exclusion.

# detsim ARM64 — deterministic arm64 kernel route (Linux 6.12.99, QEMU aarch64)

Status: **working end-to-end on arm64** (2026-12-31, extended 2027-01-01).
Self-built arm64 6.12.99 kernel, QEMU `-M virt -accel hvf` on Apple Silicon
(HVF works; boot ≈ 0.3 s, full run ≈ 0.8–1.5 s). Parity table vs x86 `main`:
[`docs/arm64-parity.md`](../../docs/arm64-parity.md).

## Acceptance (measured)

A4 workload (`workload.c`, includes `gettimeofday` since 2027-01-01):

| arm | runs | distinct hashes | result |
|---|---:|---:|---|
| full integration, seed=1 (mask 13, scx 1, mode 0, vDSO patch, kernel RNG seed=1, TMR-1) | 100 | **1** (`ccaf76fe843c8580`) | PASS |
| full integration, seed=2 | 20 | **1** (`7324d7c671fed1c5`) | seed changes result |
| TTL workload, seed=1 (TMR-1) | 100 | **1** (`TTL ok=1 loops=595 ... hash=162380f3d28e8884`) | PASS |
| TTL workload, seed=2 | 20 | **1** (`TTL ok=1 loops=595 ... hash=a10eb6fe43382b10`) | seed changes result |
| TTL, skip WITHOUT advance (mask 21 test knob) | 1 | `TTL ok=0 loops=10000` | advance is load-bearing |
| eBPF getrandom hook (mask 15, kernel RNG off) | 10 | **1** (`672fb197b9500d34`) | PASS |
| drop vDSO patch (`Image.novdso`) | 6 | 6 | nondeterministic |
| drop eBPF clock rewrite (mask 12) | 6 | 6 | nondeterministic |
| drop kernel RNG (omit `detsim_rng.seed`) | 6 | 6 | nondeterministic |
| drop fmod_ret time (mask 9) | 6 | 6 | nondeterministic |
| drop timer effect (mask 5) | 6 | 6 | nondeterministic |
| drop sched_ext (scx=0) | 6 | 6 | nondeterministic |

General concurrent workload + SMP-safe seeded sched_ext
(`workload_mt.c` + `detsched2.bpf.c`, 14 threads, 168 events, `-smp 4`):

| arm | runs | distinct | result |
|---|---:|---:|---|
| mode 2 (seeded buckets), seed 1 | 100 | **1** (`e26f6da95af64123` post-TMR-1, oh `37788dc3beda20f5`) | PASS |
| mode 2, seed 2 / 3 / 4 | 8 each | 1 each | PASS, all differ |
| mode 0 (plain FIFO) | 8 | 1 (`8c9411e08cd7d5e3`) | PASS |
| mode 1 (LIFO) | 8 | 3 | rejected (unstable) |
| CFS (`scx=0`) | 12 | 5 | nondeterministic |
| mode 2, `-smp 2` | 20 | 1 (`0fef531616f375d4`) | PASS |
| mask 12 (no clock hook) / rng 0 | 4 each | 4 each | ablations hold |

The interleaving `oh` is identical to the x86 ARM2 numbers across seeds and
modes; only values depending on arch-specific clock/RNG streams differ.

Workload: same as x86 A4 (`workload.c`, 4 threads × 24 iterations:
clock_nanosleep + spin + clock_gettime + gettimeofday + getrandom(8) +
times + atomic slot claim + sched_yield; then FNV-1a hash of 96 records + glibc
gettimeofday consumer `/t_gtod`). arm64 adaptations:
- `SYS_time` does not exist on arm64 (NR 153 is `times`). The fmod_ret-time
  probe uses `syscall(SYS_times)` and fmod_ret on `__arm64_sys_times`.
- glibc vDSO consumer helpers: `/t_clock` (clock_gettime) and `/t_gtod`
  (gettimeofday, the path busybox `date` uses on arm64).

## The six x86 pieces → arm64 (port table)

| piece | x86 A4 | arm64 | diff |
|---|---|---|---|
| vDSO | `arch_vdso_clocksource_ok()` false + `__vdso_time` fallback (kernel patch) | `drivers/clocksource/arm_arch_timer.c`: `vdso_default = VDSO_CLOCKMODE_NONE` so `__cvdso_clock_gettime`/`__cvdso_gettimeofday` fail → glibc syscall fallback; `arch/arm64/kernel/vdso/vgetrandom.c` always `getrandom_syscall()` (6.12 arm64 has CHACHA vDSO getrandom) | rewritten (different mechanism; arm64 vDSO reads CNTVCT_EL0 in EL0 and is not eBPF-hookable) |
| virtual clock | raw tracepoint sys_enter+sys_exit, x86 syscall 228, hand-written BPF | raw tracepoint **sys_exit only**, arm64 syscalls 113 (`clock_gettime`, ptr x1) and 169 (`gettimeofday`, ptr from `orig_x0` at +272); syscallno at `pt_regs+280` | rewritten ABI (offsets/numbers); simpler (only sys_exit needed) |
| kernel RNG | A3 `apply_rng_patch.py` on `drivers/char/random.c` etc. (6.12.99) | **same patch applies unchanged** (arch-independent), `detsim_rng.seed=<n>` cmdline | identical |
| fmod_ret time | `fmod_ret` on `__x64_sys_time` | same kernel patch + `CONFIG_KPROBES=y` + `CONFIG_FUNCTION_ERROR_INJECTION=y`; fmod_ret on `__arm64_sys_times` (arm64 has no `time` syscall; syscall wrappers are ALLOW_ERROR_INJECTION); user calls `syscall(SYS_times)` | rewritten target syscall, same mechanism |
| timer effect (TMR-1) | kprobe + `bpf_override_return(0)` on `__x64_sys_clock_nanosleep`/`__x64_sys_nanosleep`, advances shared virtual clock map (relative: `ceil(ns/1e6)` ticks; absolute: to deadline); `CONFIG_BPF_KPROBE_OVERRIDE=y` | same kprobe + `bpf_override_return(0)` + virtual-clock advance, arm64 kprobe ctx x0 (offset 0) = syscall pt_regs (x86 uses rdi +112); clock_nanosleep flags at regs[1] (+8), rqtp regs[2] (+16), nanosleep rqtp regs[0] (+0); mask bit 16 = skip without advance | same semantics, arch offsets re-derived; hashes identical to x86 (`ccaf76fe843c8580`, TTL `162380f3d28e8884`) |
| sched_ext FIFO | A2 `detsched.bpf.c` via python/libbpf | same `detsched.bpf.c` compiled for arm64 with clang-18 against kernel-generated `vmlinux.h`; C libbpf loader (`scxrun`) | works on arm64 6.12 (no arch restriction), `-smp 1` only |
| sched_ext SMP + seeded | ARM2 `detsched2.bpf.c` (handoff, x86 4 vCPU) | `detsched2.bpf.c` + `workload_mt.c`, verified 4 vCPU in this tree | same scheduler, same order hashes as x86 |

Two fixes made 2027-01-01 (same root cause — `x0` at `sys_exit` is the return
value, not the entry argument):
- `gettimeofday` (nr 169): pointer read from `pt_regs.orig_x0` (+272); second
  field scaled as `tv_usec`. Previously returned real wall time.
- eBPF `getrandom` (nr 278): buffer pointer also from `orig_x0`; mask 15 with
  kernel RNG off now 10/10 identical (previously untested/broken).

## Kernel build (OrbStack Ubuntu arm64, native, ~10 min full / ~1-2 min incremental)

Source: `linux-6.12.99.tar.xz` (kernel.org sha256
`6a477222c132033381cda981eb0127f29fbcbba17e820283bc21290f8e408629`).

```sh
cd linux-6.12.99
python3 ../apply_rng_patch.py .
python3 ../apply_arm64_vdso_patch.py .
python3 ../apply_arm64_misc_patch.py .
make ARCH=arm64 defconfig
./scripts/config --file .config -e BPF_SYSCALL -e BPF_JIT -e BPF_EVENTS \
  -e DEBUG_INFO -e DEBUG_INFO_BTF -e DEBUG_INFO_DWARF5 -e SCHED_CLASS_EXT \
  -e FTRACE_SYSCALLS -e FUNCTION_TRACER -e DYNAMIC_FTRACE -e FTRACE \
  -e BPF_STREAM_PARSER -e FPU -d DEBUG_INFO_NONE -d RANDOMIZE_BASE \
  -d DEBUG_INFO_REDUCED -e KPROBES -e KPROBE_EVENTS -e PERF_EVENTS \
  -e FUNCTION_ERROR_INJECTION -e BPF_KPROBE_OVERRIDE
make ARCH=arm64 olddefconfig
make -j7 ARCH=arm64 Image
```

vDSO ablation kernel: revert the two vDSO files (arm_arch_timer `VDSO_CLOCKMODE_ARCHTIMER`,
vgetrandom original), rebuild → `Image.novdso`.

## Run

```sh
# on the Mac (QEMU 11.1.2 with hvf)
./run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
# e.g. A4 integration
./run.sh 1 13 1 1 1 0 workload
# seeded bucket sched_ext on 4 vCPUs
./run.sh 1 13 1 1 4 2 workload_mt
# ablations
./run_novdso.sh 1 13 1 1 1 0 workload
```
cmdline: `console=ttyAMA0 rdinit=/init panic=-1 nokaslr random.trust_cpu=off
ds.seed=$S ds.mask=$M ds.scx=$X ds.mode=$M detsim_rng.seed=$S`.
Mask bits: 1=clock rawtp (113+169), 2=rand rawtp, 4=fmod_ret time, 8=fmod_ret
sleep skip. `ds.wl=workload_mt` selects the concurrent workload. `init` runs
`scxrun` on CPUs 1-3 when they exist (`-smp 2/4`); plain FIFO `detsched.bpf.o`
still needs `-smp 1` (the SMP-safe scheduler is `detsched2.bpf.c`).

## Build tools / blockers

- **FTLC**: this Mac's `ftlc` is Mach-O aarch64; `ftlc-a64-linux` 0.5.9 was
  downloaded from `https://rysana.com/ftlc/releases/0.5.9/ftlc-a64-linux` into
  OrbStack and works (static binaries). `workload.c`, `workload_mt.c` and
  `detsim_eff_arm64.c` are built with FTLC a64-linux. `scxrun` links system
  libbpf (FTLC refuses prebuilt libs) and `detsched*.bpf.o` are clang-18 BPF
  (research exception, same as x86).
- OrbStack has no `/dev/kvm`; the deterministic guest is run on the Mac's QEMU
  with HVF (no TCG needed). OrbStack's own kernel (7.2.12-orbstack) lacks
  sched_ext and is unmodifiable → self-built kernel required.
- Not ported: QEMU TCG+icount, patched-QEMU record/replay/savevm, eBPFOS
  components, speed measurements. See `docs/arm64-parity.md`.

## Fault-event engine (v1.0 FLT-1/2/3/4/5/6 in the arm64 kernel lane, 2027-01-01)

Ported from x86 A4 (`2034bfd`): seed plan file via `ds.fault=<name>` cmdline and
`detsim_eff <seed> <mask> [seedfile] -- cmd`. Raw tracepoint `sys_enter`
maintains the per-run sequence counter (`mseq`) for comm prefix `workload`,
walks ≤32 fault records (`mfault`), and uses the exact `shared/fault_core.h`
decisions (FNV-1a over `seed_le64 || seq_le64`, `pct % 100 < pct`, count/window,
first-match/last-active). fmod_ret `MODIFY_RETURN` programs on the arm64 syscall
wrappers (`__arm64_sys_read/write/pread64/pwrite64/fsync/fdatasync/openat/
sendto/recvfrom/sendmsg/recvmsg`) apply the per-tid decision from `mact`.
Handlers: `clock.jump` (mctr ticks), `net.delay` (sockio 206/207/211/212),
`net.loss` (sendto ret=len, sendmsg→0, else -EAGAIN), `disk.errno` (bitmask
write/pwrite=1 (64/68), fsync/fdatasync=2 (82/83), openat=4 (56), read/pread=8
(63/67), stdio fd skip, count/pct), `proc.kill` (bpf_send_signal), `proc.pause`
(seq skip).

arm64 differences: raw `sys_enter` arg offsets are `regs[0..2]` at +0/+8/+16
(x86 +112/+104/+96); syscall numbers are asm-generic; there is no `open`
syscall (only `openat` 56) and no `fsync_range`, so those branches are omitted;
the fault program is large enough that the verifier log is disabled
(`load_rawtp_quiet`, otherwise ENOSPC from a full 64 KB log buffer). The
kprobe-sleep/clock/RNG effects are unchanged.

Verification (`workload_faults.c`, seed 1, full stack mask 13 + scx + RNG;
`results/out3_faults_arm64.txt`, x86 identical hashes):

| arm | arm64 hash (2/2 same) | x86 hash | observable |
|---|---|---|---|
| no fault (`-`) | `1ff080d307db2d5c` | same | baseline |
| `clock.jump at=1 ms=5000` | `0ed263fcd7f4bd5e` | same | t0 1700001000 → 1700001005 |
| `disk.errno at=1 errno=EIO ops=15 count=0` | `f79b4dd74467f35d` | same | open=-1 |
| `net.loss at=1 pct=100` | `3b022c10b087886b` | same | recv=-1 (sendto ret=5) |
| `proc.pause at=2 actor=0 until=6` | `1ff080d307db2d5c` | same | completes |
| `all.seed` | `b290ffd70b49b128` | same | t0 +5 s, open=-1, recv=-1 |
| `proc.kill at=2 actor=0 count=1 signal=SIGKILL` | status 9 | status 9 | killed |

Note: the first `getrandom` in the main task differs between the x86 and arm64
FTLC runtimes (different runtime RNG draws before `main`), so
`workload_faults.c` reads its random word in a fresh thread (thread stream keys
match across arches); this changed the x86 fault hashes and both lanes were
re-measured to the values above. Main workload (`ccaf76fe843c8580`) and TTL
(`162380f3d28e8884`) are unaffected with no fault file.


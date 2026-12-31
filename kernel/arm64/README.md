# detsim ARM64 — deterministic arm64 kernel route (Linux 6.12.99, QEMU aarch64)

Status: **working end-to-end on arm64** (2026-12-31). Self-built arm64 6.12.99
kernel, QEMU `-M virt -accel hvf` on Apple Silicon (HVF works; boot ≈ 0.3 s,
full run ≈ 0.8 s). A4-equivalent workload, same seed 100/100 identical hash.

## Acceptance (measured)

| arm | runs | distinct hashes | result |
|---|---:|---:|---|
| full integration, seed=1 (mask 13, scx 1, vDSO patch, kernel RNG seed=1) | 100 | **1** (`e85134530a09a6b8`) | PASS |
| full integration, seed=2 | 20 | **1** (`23b36ab04ab63981`) | seed changes result |
| drop vDSO patch (`Image.novdso`) | 6 | 6 | nondeterministic |
| drop eBPF clock rewrite (mask 12) | 6 | 6 | nondeterministic |
| drop kernel RNG (omit `detsim_rng.seed`) | 6 | 6 | nondeterministic |
| drop fmod_ret time (mask 9) | 6 | 6 | nondeterministic |
| drop timer effect (mask 5) | 6 | 6 | nondeterministic |
| drop sched_ext (scx=0) | 6 | 6 | nondeterministic |

Workload: same as x86 A4 (`workload.c`, 4 threads × 24 iterations:
clock_nanosleep + spin + clock_gettime + getrandom(8) + time-value syscall +
atomic slot claim + sched_yield; then FNV-1a hash of 96 records + glibc clock
consumer). arm64 adaptations:
- `SYS_time` does not exist on arm64 (NR 153 is `times`). The fmod_ret-time
  probe uses `syscall(SYS_times)` and fmod_ret on `__arm64_sys_times`.
- The glibc vDSO consumer is a tiny clang-glibc helper `/t_clock` calling
  `clock_gettime(CLOCK_REALTIME)` (busybox's `date` uses `time()`/gettimeofday
  which the clock raw-tracepoint hook doesn't rewrite: gettimeofday is not
  intercepted, see below).

## The six x86 pieces → arm64 (port table)

| piece | x86 A4 | arm64 | diff |
|---|---|---|---|
| vDSO | `arch_vdso_clocksource_ok()` false + `__vdso_time` fallback (kernel patch) | `drivers/clocksource/arm_arch_timer.c`: `vdso_default = VDSO_CLOCKMODE_NONE` so `__cvdso_clock_gettime` returns -1 → glibc syscall fallback; `arch/arm64/kernel/vdso/vgetrandom.c` always `getrandom_syscall()` (6.12 arm64 has CHACHA vDSO getrandom) | rewritten (different mechanism; arm64 vDSO reads CNTVCT_EL0 in EL0 and is not eBPF-hookable) |
| virtual clock | raw tracepoint sys_enter+sys_exit, x86 syscall 228, hand-written BPF | raw tracepoint **sys_exit only**, arm64 syscall 113; ctx arg is `pt_regs*` (no id), syscallno at `pt_regs+280`, arg pointer in `regs[1]` (+8) | rewritten ABI (offsets/numbers); simpler (only sys_exit needed) |
| kernel RNG | A3 `apply_rng_patch.py` on `drivers/char/random.c` etc. (6.12.99) | **same patch applies unchanged** (arch-independent), `detsim_rng.seed=<n>` cmdline | identical |
| fmod_ret time | `fmod_ret/ktime_get_real_seconds` after `ALLOW_ERROR_INJECTION(ktime_get_real_seconds)` kernel patch; user `syscall(SYS_time)` | same kernel patch + `CONFIG_KPROBES=y` + `CONFIG_FUNCTION_ERROR_INJECTION=y`; fmod_ret on `__arm64_sys_times` (arm64 has no `time` syscall; syscall wrappers are ALLOW_ERROR_INJECTION); user calls `syscall(SYS_times)` | rewritten target syscall, same mechanism |
| timer effect | fmod_ret on `__x64_sys_clock_nanosleep` / `__x64_sys_nanosleep` return 1 | fmod_ret on `__arm64_sys_clock_nanosleep` / `__arm64_sys_nanosleep` return 1 | identical except symbol names |
| sched_ext FIFO | A2 `detsched.bpf.c` via python/libbpf | same `detsched.bpf.c` compiled for arm64 with clang-18 against kernel-generated `vmlinux.h`; C libbpf loader (`scxrun`) | works on arm64 6.12 (no arch restriction); loader rewritten C |
| eBPF getrandom rewrite (optional mask bit 2) | x86 syscall 318 | arm64 syscall 278, arg buf in x0 / len x1 at sys_exit | ported in `detsim_eff_arm64.c`, unused in full mask 13 (kernel RNG used) |

Not carried / differences: arm64 glibc `gettimeofday(2)` (syscall 169, arg in x0)
is *not* rewritten by the current clock raw-tracepoint hook (the hook handles 113
only in practice; a 169 branch exists but glibc's gettimeofday path still
returns real time — open item). Does not affect the workload/hash. No TSC (uses
CNTVCT_EL0); no `orig_ax`; syscall numbers asm-generic.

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
  -d DEBUG_INFO_REDUCED -e KPROBES -e FUNCTION_ERROR_INJECTION
make ARCH=arm64 olddefconfig
make -j7 ARCH=arm64 Image
```

vDSO ablation kernel: revert the two vDSO files (arm_arch_timer `VDSO_CLOCKMODE_ARCHTIMER`,
vgetrandom original), rebuild → `Image.novdso`.

## Run

```sh
# on the Mac (QEMU 11.1.2 with hvf)
./run.sh <seed> <mask> <scx> [rng=1] [smp=1]
# e.g. ./run.sh 1 13 1 1 1
```
cmdline: `console=ttyAMA0 rdinit=/init panic=-1 nokaslr random.trust_cpu=off
ds.seed=$S ds.mask=$M ds.scx=$X detsim_rng.seed=$S`.
Mask bits: 1=clock rawtp, 2=rand rawtp (unused in full), 4=fmod_ret time,
8=fmod_ret sleep skip. Use `-smp 1`: the single-DSQ sched_ext FIFO only feeds
CPU0, so >1 vCPU starves kworkers (watchdog fires after 30 s).

## Build tools / blockers

- **FTLC**: this Mac's `ftlc` is Mach-O aarch64; `ftlc-a64-linux` 0.5.9 was
  downloaded from `https://rysana.com/ftlc/releases/0.5.9/ftlc-a64-linux` into
  OrbStack and works (static binaries). `workload.c` and `detsim_eff_arm64.c`
  are built with FTLC a64-linux. `scxrun` links system libbpf (FTLC refuses
  prebuilt libs) and `detsched.bpf.o` is clang-18 BPF (as A2 on x86).
- OrbStack has no `/dev/kvm`; the deterministic guest is run on the Mac's QEMU
  with HVF (no TCG needed). OrbStack's own kernel (7.2.12-orbstack) lacks
  sched_ext and is unmodifiable → self-built kernel required.
- Busybox `date`/glibc `time()` returns real time on arm64 because that path
  isn't intercepted by the clock hook; replaced with `/t_clock` helper.

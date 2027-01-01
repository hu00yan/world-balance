# arm64 port — x86 A4 pieces vs the arm64 kernel route

Status 2027-01-01: **working end-to-end on arm64**, with parity vs x86 measured in
[`docs/arm64-parity.md`](arm64-parity.md). Self-built arm64 Linux 6.12.99 kernel,
QEMU `-M virt -accel hvf` on Apple Silicon (HVF, no TCG; boot ≈ 0.3 s, full run ≈ 0.8–1.5 s).
The A4 workload (4 threads × 24 iterations, now including `gettimeofday`), same seed
**100/100 identical hash** (`ccaf76fe843c8580`, the same digest as x86).

Full build/run recipe: [`kernel/arm64/README.md`](../kernel/arm64/README.md)
(scripts in `kernel/arm64/src/`, raw evidence in `kernel/arm64/results/`).
The userspace `wb` ptrace tracer stays Linux **x86_64** only; on arm64 determinism runs
through this kernel-level route.

## Acceptance (measured)

| arm | runs | distinct hashes | result |
|---|---:|---:|---|
| full integration, seed=1 (mask 13, scx 1, mode 0, vDSO patch, kernel RNG seed=1) | 100 | **1** (`ccaf76fe843c8580`) | PASS |
| full integration, seed=2 | 20 | **1** (`7324d7c671fed1c5`) | seed changes result |
| eBPF getrandom hook (mask 15, kernel RNG off) | 10 | **1** (`672fb197b9500d34`) | PASS |
| drop vDSO patch (`Image.novdso`) | 6 | 6 | nondeterministic |
| drop eBPF clock rewrite (mask 12) | 6 | 6 | nondeterministic |
| drop kernel RNG (omit `detsim_rng.seed`) | 6 | 6 | nondeterministic |
| drop fmod_ret time (mask 9) | 6 | 6 | nondeterministic |
| drop timer effect (mask 5) | 6 | 6 | nondeterministic |
| drop sched_ext (scx=0) | 6 | 6 | nondeterministic |
| 14-thread SMP workload, seeded sched_ext mode 2, 4 vCPUs | 100 | **1** (`0b7b1e31c631ef1f`) | PASS, order hash `37788dc3beda20f5` = x86 ARM2 |

## The x86 pieces → arm64 (difference table)

| piece | x86 A4 (`main`) | arm64 | diff |
|---|---|---|---|
| vDSO | `arch_vdso_clocksource_ok()` false + `__vdso_time` fallback (kernel patch) | `drivers/clocksource/arm_arch_timer.c`: `vdso_default = VDSO_CLOCKMODE_NONE` so `__cvdso_clock_gettime`/`__cvdso_gettimeofday` fail → glibc syscall fallback; `arch/arm64/kernel/vdso/vgetrandom.c` always `getrandom_syscall()` (6.12 arm64 has CHACHA vDSO getrandom) | rewritten — different mechanism; arm64 vDSO reads `CNTVCT_EL0` in EL0 and is not eBPF-hookable |
| virtual clock | raw tracepoint sys_enter+sys_exit, x86 `clock_gettime` 228 & `gettimeofday` 96; pointer saved at enter (`si` for 228, `di` for 96); `struct timespec` / `struct timeval` (usec = nsec/1000) | raw tracepoint **sys_exit only**, arm64 syscalls 113 (`clock_gettime`, ptr in x1) and 169 (`gettimeofday`, ptr from `pt_regs.orig_x0` at +272); syscallno at `pt_regs+280` | rewritten ABI (offsets/numbers); simpler (only sys_exit needed) |
| kernel RNG | A3 `apply_rng_patch.cpp` on `drivers/char/random.c` etc. (6.12.99) | **same patch applies unchanged** (arch-independent), `detsim_rng.seed=<n>` cmdline | identical |
| fmod_ret time | `fmod_ret` on `__x64_sys_time` (syscall boundary) | same kernel patch + `CONFIG_KPROBES=y` + `CONFIG_FUNCTION_ERROR_INJECTION=y`; fmod_ret on `__arm64_sys_times` (arm64 has no `time` syscall; syscall wrappers are `ALLOW_ERROR_INJECTION`); user calls `syscall(SYS_times)` | rewritten target syscall, same mechanism |
| timer effect | fmod_ret on `__x64_sys_clock_nanosleep` / `__x64_sys_nanosleep` return 1 | fmod_ret on `__arm64_sys_clock_nanosleep` / `__arm64_sys_nanosleep` return 1 | identical except symbol names |
| sched_ext FIFO | A2 `detsched.bpf.c` via python/libbpf; `-smp 1` | same `detsched.bpf.c` compiled for arm64 with clang-18 against kernel-generated `vmlinux.h`; C libbpf loader (`scxrun`) | works on arm64 6.12 (no arch restriction), `-smp 1` only |
| sched_ext SMP + seeded | ARM2 `detsched2.bpf.c` (x86 4 vCPU) | `detsched2.bpf.c` + `workload_mt.c` (14 threads), verified 4 vCPU | same scheduler, same order hashes as x86 |
| eBPF getrandom rewrite (mask bit 2) | x86 syscall 318, arg buf in `si` / len `dx` (saved at enter) | arm64 syscall 278, buf in orig x0 / len x1 at sys_exit | ported in `detsim_eff_arm64.c`; 10/10 with kernel RNG off |

Fixed 2027-01-01 on arm64 (same root cause: at `sys_exit`, x0 is the return value, not the
entry argument — arm64 saves the entry x0 in `pt_regs.orig_x0` at +272):
`gettimeofday` (169) and eBPF `getrandom` (278) now both read the argument from `orig_x0`
and the `tv_usec` field has the right scale. See `docs/arm64-parity.md`.

On the x86 side `gettimeofday(2)` (96) was added to the A4 raw-tracepoint clock hook
(mask bit 1) in this same change, since it had previously been left unhooked and only
looked fine because the x86 vDSO path routed `time()`/`clock_gettime` through 228. The
A4 workload now folds `gettimeofday` into its record hash and its glibc consumer is
`/t_gtod`.

## Differences / still not carried

- Parity gaps that remain on arm64: QEMU TCG + `-icount` virtual time, patched-QEMU
  record/replay + `savevm/loadvm` (HVF has no icount), the eBPFOS 7.1.8 component layer
  (x86-64 only), speed vs host native (not measured). See `docs/arm64-parity.md`.
- No TSC (uses `CNTVCT_EL0`); no `orig_ax`; syscall numbers are `asm-generic`.
- `SYS_time` does not exist on arm64 (NR 153 is `times`); the fmod_ret-time probe uses
  `syscall(SYS_times)` and the hook targets `__arm64_sys_times`.
- glibc vDSO consumers are tiny helpers: `/t_clock` (clock_gettime) and `/t_gtod`
  (gettimeofday).
- Plain FIFO `detsched.bpf.c` must run with `-smp 1` (single DSQ feeds CPU0 only); use
  `detsched2.bpf.c` (modes 0/2) for `-smp 2/4`.
- OrbStack has no `/dev/kvm` and its own kernel (7.2.12-orbstack) lacks sched_ext and is
  unmodifiable → self-built 6.12.99 kernel is required; the guest runs on the Mac's QEMU
  with HVF. `ftlc-a64-linux` (0.5.9) builds `workload.c`, `workload_mt.c` and
  `detsim_eff_arm64.c`; `scxrun` links system libbpf (FTLC refuses prebuilt libs) and
  `detsched*.bpf.o` are clang-18 BPF (research-only use of clang, same as A2 on x86).

## Run

```sh
# on the Mac (QEMU 11.1.2 with hvf), from kernel/arm64/src/ with Image + initrd.cpio.gz present
./run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
# e.g. A4 integration, SMP seeded sched_ext
./run.sh 1 13 1 1 1 0 workload
./run.sh 1 13 1 1 4 2 workload_mt
```

cmdline: `console=ttyAMA0 rdinit=/init panic=-1 nokaslr random.trust_cpu=off
ds.seed=$S ds.mask=$M ds.scx=$X ds.mode=$MODE ds.wl=$WL detsim_rng.seed=$S`.
Mask bits: 1=clock rawtp (113+169), 2=rand rawtp, 4=fmod_ret time, 8=fmod_ret sleep skip.

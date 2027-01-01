# world-balance speed — where the 0.79 s goes, and what paid off

Measured 2027-01-01/02 on `egress-a` (8 vCPU AMD EPYC, KVM), 500 000 ops of the FTLC
`target bench` loop (6 syscalls/op: `pwrite`, `pread`, `clock_gettime`, `getrandom`,
`sendto`, `recvfrom` = 3 000 000 syscalls). FTLC 0.6.1 for every binary.

## 0. The number, stated unambiguously

The spec's "0.62× host native" and the 6.18 record's "0.46×" are **time ratios**
`T_guest / T_native` (lower is better). In that convention the 6.18 guest at 0.79 s
against a 1.713 s host native was *faster* than native (2.17×), not slower; the earlier
"0.46–0.62× native" reading as a speed ratio was a label inversion, not a regression.

Both forms are listed from here on:

| | T_guest (500k ops) | T_native (500k ops) | time ratio (guest/native, lower = better) | speed ratio (native/guest) |
|---|---|---|---|---|
| 6.12.99 pin, full stack, before this work | 1.01–1.07 s | 1.70–1.77 s | 0.62× | 1.62× |
| 6.18.71 candidate, full stack, before | 1.07 s | 1.72 s | 0.62× | 1.60× |
| **6.12.99 pin, after (mask 45 + scx + RNG)** | **0.69–0.72 s** | 1.72 s | **0.40×** | **2.46×** |
| **6.18.71 candidate, after** | **0.70–0.82 s** | 1.72 s | **0.42×** | **2.39×** |

Host native = same FTLC binary on the host, `/dev/shm` (tmpfs), `mitigations=off pti=off`
only inside the guest (the host cannot turn its own mitigations off, which is why the
guest ends up faster per syscall than the host).

Command (host native):

    /usr/bin/time -f %e ./staff_target bench /dev/shm/bn.bin 500000
    # 1.70 / 1.70 / 1.71 / 1.73 / 1.73 / 1.77 s  (mean 1.72 s)

Command (guest, one arm; `run_speed.sh` in `speed/`):

    qemu-system-x86_64 -m 1024 -smp 1 -kernel bzImage -initrd initrd.cpio.gz \
      -append "console=ttyS0 rdinit=/init panic=-1 quiet mitigations=off pti=off nokaslr
               random.trust_cpu=off clocksource=tsc nowatchdog ds.seed=1 ds.mask=45 ds.scx=1
               ds.ops=500000 detsim_rng.seed=1" -nographic -no-reboot -enable-kvm -cpu host
    # GUEST_T0/GUEST_T1 = /proc/uptime delta printed by the init around the bench

Note: the 0.79 s figure in `docs/kernel-upgrade-6.18.md` did not reproduce on this box
today (the same 6.18.71 build measured 1.07 s for the full stack); the within-session
host baseline stayed at 1.70–1.77 s. All "before" numbers below are re-measured in the
same session as the "after" numbers.

## 1. Where the time goes (before the fix)

Per-syscall cost measured with a dedicated micro loop (`micro.c`, rdtsc, 300k calls each,
in `~/wbspeed` on egress-a), guest = patched 6.12.99 `mask 0` + kernel RNG:

| syscall (1 call) | host native cyc | guest cyc | guest with clock rawtp (mask 1) |
|---|---|---|---|
| `getpid` (bare syscall floor) | 553–597 | 164 | 286 (+122) |
| `pwrite` | 2084 | 620 | 750 |
| `pread` | 1000 | 270 | 371 |
| `clock_gettime` (vDSO→syscall patch) | 84 | 340 | 567 |
| `gettimeofday` | 91 | 365 | 576 |
| `getrandom(8)` | 1140 | 310 (after fix; **3076 before**) | 3190 |
| `sendto`+`recvfrom` pair | 5209 | 1250 | 1590 |
| `sched_yield` | 1836 | 380 | 488 |

Bench-op accounting: 500k × (pwrite 620 + pread 270 + clock_gettime 340 + getrandom 310
+ sockrw 1250) ≈ 1.4e9 cycles ≈ 0.44 s at 3.2 GHz — matches the measured guest
"plain + kernel RNG" arm (0.51–0.54 s) to within the loop overhead.

Hook costs (same-session, interleaved arms where noted):

| component | cost over plain+rng |
|---|---|
| kernel seeded RNG (patch) | **−0.30 s** vs plain (CRNG arm) |
| clock raw tracepoint, sys_enter + sys_exit | **+0.15 s** (+~150 cyc/syscall on all 3M syscalls) |
| clock raw tracepoint, sys_exit only (bit 32) | **+0.10 s** |
| sched_ext FIFO (`scx`) | +0.03 s |
| fmod_ret `__x64_sys_time` (time() hook) | 0 (the bench never calls time()) |
| kprobe skip on nanosleep (timer effect) | 0 (the bench never sleeps) |

The user-space lanes the harness also carries are not the benchmark mode and are 20–50×
slower: ptrace 247.65 µs/op = 51.05× native, 6.00 events/op, 41.27 µs/event (re-measured
today: `./bin/speedbench --ops 20000 --target ./bin/target`); seccomp user-notify
116.60 µs/op = 24.04× native. The kernel lane has **zero ptrace stops**: the only
per-syscall interception is one BPF program on the sys_exit raw tracepoint, and none at
all for the 5/6 syscalls that do not need a decision.

## 2. The top cost: a wall-clock CRNG wait inside `getrandom`

The micro loop showed something odd: the *first* `getrandom` loop in a process costs
~3076 cycles/call, while a second loop in the same process costs ~310. Splitting the
first loop shows the cost is a **fixed ~0.26–0.29 s per process**, independent of the
call count:

    3000   calls: 275,025.8 cyc/call  (= 825M cycles)
    300000 calls:   3,081.7 cyc/call  (= 924M cycles)

Root cause: `SYSCALL_DEFINE3(getrandom)` calls `wait_for_random_bytes()` whenever
`crng_ready()` is false. In the guest `random.trust_cpu=off` and there are no entropy
sources, so the CRNG only becomes ready ~0.25 s (host wall clock) after boot; every
`getrandom` in the workload blocks on that wait until then. That is not a determinism
property — the kernel RNG patch already answers `getrandom` from the per-task stream —
and the wait length depends on host timing.

## 3. Changes

1. **RNG patch skips the CRNG wait when the deterministic RNG is active**
   (`kernel/a3/src/apply_rng_patch.cpp`, new hunk in `drivers/char/random.c`):

       if (!crng_ready() && !(flags & GRND_INSECURE) && !detsim_rng_on()) {

   Applied to both 6.12.99 and 6.18.71 trees. getrandom(8) 3076 → 310 cyc/call.
   Effect on the full stack: 1.07 s → 0.78 s (6.18), 1.01 s → 0.74 s (6.12).

2. **Clock fast path, mask bit 32 (`EFF_MASK_CLKFAST`)** in
   `kernel/a4/src/detsim_eff.c` + `shared/eff_core.h`: the clock hook no longer attaches
   the `sys_enter` raw-tracepoint program that saved the user pointer into a map; the
   `sys_exit` program reads the argument pointer straight from `pt_regs->si` (clock_gettime)
   / `di` (gettimeofday) and increments the same shared tick counter. Values are identical
   (`d17060ad8c99870e` clock-only checksum, `3d2bd145c21fde29` full checksum before/after).
   Effect: −0.05…−0.07 s off the full stack (0.74 → 0.69 s).
   Kept behind a mask bit so the old two-program path (mask 13) stays available for
   bisection; the acceptance pins were checked with both mask 13 and mask 45.

## 4. Before / after, per arm

Same session, same box, 3–5 reps each (`mitigations=off pti=off`, `-smp 1 -m 1024 -cpu host`):

| arm | 6.12 before | 6.12 after | 6.18 before | 6.18 after |
|---|---|---|---|---|
| plain (mask 0) | 0.843 | 0.810 | 0.900 | 0.827 |
| + kernel RNG | 0.813 | 0.510 | 0.790 | 0.520 |
| + clock rawtp (mask 1) | 1.033 | 0.653 | 0.943 | 0.673 |
| + clock exit-only (mask 33) | — | 0.623 | — | 0.620 |
| mask 13, no scx | 1.070 | 0.790 | 1.070 | 0.830 |
| scx only | 0.843 | 0.550 | 0.823 | 0.563 |
| **full stack (mask 13 + scx + RNG)** | **1.013** | **0.740** | **1.073** | **0.817** |
| **full stack, bit 32 (mask 45 + scx + RNG)** | — | **0.693** | — | **0.717** |

## 5. What did not pay off, and the measuring traps

- **fmod_ret on `__x64_sys_time` looked like +0.13 s** when arms were run in blocks
  (mask 4 vs rng), but interleaving the two arms shows 0.525–0.540 s vs 0.525–0.540 s.
  It was host drift between blocks, not the hook. Arm order must be interleaved.
- **Dropping the `sys_enter` program only saved ~0.05–0.07 s, not half the 0.15 s**: the
  remaining exit program still runs on every one of the 3M syscalls (its syscall-number
  filter is the first instruction). The residual clock cost is mostly that filter.
- **kprobe on the syscall symbol** (measured earlier, `docs/kernel-upgrade-6.18.md` §speed)
  costs more than the global raw tracepoint (int3 trap); kept out.
- **The 0.79 s number recorded for 6.18 was not reproducible today** (same build: 1.07 s);
  treat cross-day guest numbers as ±30 % and always re-measure host native beside them.

## 5b. Rebuild hygiene (a trap hit while measuring)

`~/wb-kernel-6.18/linux-6.18.71` on egress-a is shared: another thread edited
`kernel/sched/ext.c` after the recorded 6.18 build, so a plain `make bzImage` in that
tree produces a kernel whose A4 hash is nondeterministic (it was the ext.c edit, not
this patch). The 6.18 kernel used for every number here was rebuilt from the pristine
`linux-6.18.71.tar.xz` plus `apply_patches` / `apply_rng_patch` / `apply_scx_618_patch`
from main; that build reproduces `ccaf76fe843c8580` 100/100.

## 5c. vDSO virtual clock: designed, evaluated, rejected

The remaining ~0.10 s is the sys_exit raw tracepoint program that filters 3 M syscalls.
The asked-for alternative — make `clock_gettime` / `gettimeofday` / `time()` answer from a
shared virtual-clock page read by the guest vDSO, so no syscall (and no BPF) is on the
clock path — was evaluated against the actual 6.12.99 vDSO/vvar code and rejected for
these concrete couplings:

1. **vvar is a kernel-owned read-only page.** `map_vdso()` maps the `[vvar]` VMA with
   `VM_READ|VM_MAYREAD|VM_IO|VM_DONTDUMP|VM_PFNMAP` and `vvar_fault()` inserts
   `__vvar_page` with `vmf_insert_pfn()`. The kernel updates that page itself
   (seq/clock_mode/basetime per clock, time-namespace offsets). A vDSO clock cannot
   advance a per-call counter there: the counter would have to be incremented in user
   mode. Making vvar writable would put kernel-published timekeeping state in reach of
   the workload; a second writable special mapping would need a new `[vclk]` VMA, a new
   fault handler, and a new symbol offset in the generated vdso image
   (`image->sym_*`, used by `vvar_fault` to dispatch pages).
2. **The tick counter is shared with the effect layer, not just read.** Each call
   consumes the next 1 ms tick (n = seed*1e6 + counter, one increment per
   clock_gettime/gettimeofday), and the sleep-skip kprobe and the `clock.jump` fault hook
   *advance the same counter* (BPF array map `mctr`, one global word across all tasks).
   Moving that word into a user-mapped page forces the kprobe and the `fault_enter` raw
   tracepoint to `bpf_probe_write_user` into whichever task's mapping is current, and
   changes it from a global kernel counter to a per-mm one. That is a new kernel-to-user
   memory coupling in the effect layer that `shared/eff_core.h` / `Clock.lean` model as
   pure kernel state, and it is the one piece of the design that gives no way to keep
   the Lean model and the CBMC-refined decision function true.
3. **It removes syscalls from the fault engine's sequence space.** `fault_enter` numbers
   every syscall of the workload (`mseq`; windows are `seq >= at && seq < until`, pct
   draws hash `seed || seq`). Dropping the two clock syscalls per iteration shifts every
   seq-indexed window, so the fault-arm pins (`clock.jump at=1`, `disk.errno at=1`, ...)
   move even if the deterministic value order is unchanged.
4. **The vvar API itself differs between the two kernels we support.** 6.12 has one
   `struct vdso_time_data`; 6.18 renamed it per clock to `struct vdso_clock` (the vDSO
   clock patch already carries both signatures). A vDSO-side virtual clock would need two
   implementations plus new vdso-image symbols kept in sync, for a ~0.10 s (14 % of the
   current full stack) gain, while the clock syscall is also a scheduling point the
   A4/TTL pins were recorded with.

**What was tried in its place (measured, negative):** a per-call BTF `fexit` hook on
`__x64_sys_clock_gettime` / `__x64_sys_gettimeofday` (mask bit 64, same arithmetic and
same counter, no raw tracepoint): correct hashes (`ccaf76fe843c8580`, bench checksum
`3d2bd145c21fde29`) but **slower** — full stack with mask 77 (13|64) is 1.03–1.07 s on
both kernels vs 0.68–0.78 s with the exit-only raw tracepoint (mask 45). The BPF
trampoline call per clock reader costs ~0.7 µs (500 k calls), more than the raw
tracepoint program costs across all 3 M syscalls. The bit stays in the loader as a
documented negative, off by default.

## 6. Residual ceiling

The floor after the two fixes is the "plain + kernel RNG" arm: 0.51–0.54 s for 3M
syscalls, of which the guest kernel itself spends ~0.44 s (micro sum above). The guest
is already ~2× cheaper per syscall than the host native path because the host runs with
its Spectre/Meltdown mitigations on. What is left above the floor:

- clock exit-only raw tracepoint: ~0.10 s (one BPF program per syscall, 3M runs) — the
  vDSO route is rejected above and the fexit route measured slower (1.03 s), so this is
  the practical floor without moving the effect layer's shared tick into user memory,
- sched_ext: ~0.03 s,
- time() and sleep hooks: 0 in this workload.

Getting materially below ~0.6 s would need the clock effect moved out of the per-syscall
BPF path (e.g. a vDSO-visible virtual clock), which is a semantics change rather than a
hook optimisation and is out of scope here.

## 7. Hash pins (unchanged, re-verified with both kernels and both masks)

Full battery on `bzImage.612.crng` and `bzImage.618.crng` (both containing the CRNG-wait
hunk), mask 13 + scx + RNG:

- A4 seed 1 ×100 → `ccaf76fe843c8580` (100/100)
- seed 2 ×20 → `7324d7c671fed1c5` (20/20)
- TTL seed 1 ×100 → `162380f3d28e8884` (100/100)

and the mask-45 (bit 32) spot checks give the same digests: A4 `ccaf76fe843c8580`,
full-stack bench checksum `3d2bd145c21fde29`, clock-only checksum `d17060ad8c99870e`.

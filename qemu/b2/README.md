# detsim B2 — TCG speed + deterministic time without losing JIT chaining

Date 2026-12-31 · machine **egress-b** (AMD EPYC, 8 vCPU KVM guest, Linux 6.18.0-boxd6) ·
QEMU **8.2.2** (Ubuntu/Debian `1:8.2.2+ds-0ubuntu1.20`) · guest: Alpine `vmlinuz-virt`
(6.6.134) initramfs, 1 vCPU, 512 MB · guest binaries compiled with **FTLC** (`-O2 -mno-avx
-mno-avx2`; FTLC emits AVX otherwise and the `qemu64` CPU model has no AVX).

## TL;DR

- **The premise "`-icount` breaks TB chaining, so it is slow" is false on QEMU 8.2.2.**
  Source: `translator_use_goto_tb()` (`accel/tcg/translator.c`) only checks `CF_NO_GOTO_TB`;
  icount only sets `CF_USE_ICOUNT`, and the x86 `jmp_opt` path stays enabled. Measured: with
  `-icount shift=0,sleep=off,align=off` our main compute workload runs **1.02–1.03×** the
  time of plain TCG, while forcing `-d nochain` costs **2.2–2.6×**.
- **`shift` is what makes icount slow.** `shift=10` (the value the earlier B1 runs used) is
  **~20× slower** than `shift=0`: virtual time advances 1024 ns per instruction, so the
  guest kernel's 1 ms tick arrives every ~1000 guest instructions. `shift=0` keeps the
  virtual clock at 1 ns/instruction and is the fast deterministic setting.
- **Answer for (a)-(c):** pure TCG is **1.1–3×** native on tight CPU / syscall microbenches,
  icount `shift=0` adds **0–15 %** on normal code (up to **2.2×** on 4-instruction
  tiny-TB loops and **2.6×** end-to-end kernel boot). Deterministic time without icount is
  **not available** from stock QEMU: pure TCG derives guest TSC/timers from host time (3/3
  runs differ), `-rr record` is not even parseable without `-icount`, and QEMU's
  record/replay explicitly requires icount (`replay/replay.c:331`). **The config that gives
  JIT speed + determinism is `-icount shift=0,sleep=off,align=off` (plus fixed `-rtc base`,
  `thread=single`, `nokaslr`, `clocksource=tsc`, cpu without `rdrand/rdseed`)**; verified
  5/5 byte-identical guest-visible time + workload hash, and a record/replay round-trip at
  the same setting.
- Note: without `sleep=off` (i.e. `sleep=on`), icount `shift=0` is **not** deterministic
  (guest TSC differs run to run) — `sleep=off` is required.

## 1. Setup / how the numbers were taken

Everything lives in `~/b2` on egress-b (QEMU already installed; `vmlinuz-virt` and `ftlc`
copied from egress-a). Guest is a single static FTLC binary used as `/init` (PID 1) in an
initramfs; it prints `BENCH_START`, does the workload, prints `BENCH_END` + guest
`rdtsc`/`CLOCK_MONOTONIC`/`CLOCK_REALTIME` readings, then powers off with
`syscall(reboot, ...)`. Host-side wall time is taken by `runmeas.py` between the
`BENCH_START` and `BENCH_END` serial lines, so kernel boot is excluded from the compute
numbers (boot is measured separately).

Guest command template (identical except the `-icount` part and the workload args):

```sh
qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 \
  -display none -no-reboot -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
  -kernel vmlinuz-virt -initrd initrd.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none \
  -serial stdio \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc \
           nowatchdog rdinit=/init -- 50000000" \
  [-icount shift=0,sleep=off,align=off]
```

Build + run:

```sh
cd ~/b2
~/b2/ftlc -O2 -mno-avx -mno-avx2 -o bench bench.c      # FTLC only, no gcc/clang
bash mkinitrd.sh                                        # bench -> initrd.cpio.gz
./proto.sh speed                                        # native/TCG/icount table (below)
./proto.sh det                                          # 5x determinism check
./proto.sh raw                                          # 3x no-icount (nondeterminism check)
python3 matrix.py speed                                 # incl. nochain + guest clocks
python3 matrix.py shift                                 # shift sweep 0..10 + auto
python3 shapes_run.py                                   # tiny / wide loop
python3 misc_run.py                                     # clock_gettime syscall / memcpy
python3 extra.py                                        # boot wall + 5x determinism
```

## 2. Results

### (a) Pure TCG (no icount) vs native

Wall-clock, same binary, same machine. Ratios are `wall_TGC / wall_native`.

| workload (`bench` etc.) | native | TCG no icount | ratio |
|---|---:|---:|---:|
| **bench** 50 M iter, mixed ALU/branch/L1-indexed store; 1.30 G guest insns (26/iter, from icount clock) | 0.2009 s | 0.3413 s (0.3413, 0.3597, 0.3414) | **1.70×** |
| **wide** 10 M iter, 8× unrolled (long TBs) | 0.1435 s | 0.2184 s (0.2184, 0.2199) | **1.52×** |
| **tiny** 200 M iter tight loop (small TBs) | 0.1214 s | 0.1365 s (0.1365, 0.1325) | **1.12×** |
| **sys** 200 k `clock_gettime` syscalls | 0.0551 s | 0.1616 s (0.1616, 0.1734) | **2.9×** |
| kernel boot + poweroff (total QEMU wall, 1 M bench) | n/a | 1.77–1.85 s | — |

(These microbenches are cache-hot user code; they are much more favourable than folklore
"TCG is 10–50× slower". Boot + syscall + device-heavy code is where TCG pays more.)

`-d nochain` (force CF_NO_GOTO_TB, i.e. what the premise assumes icount does) on the same
runtime: bench **0.881 s = 2.58× TCG**, wide 0.342 s = 1.56× TCG, tiny 0.601 s = 4.4× TCG.

### (b) With icount

| workload | TCG no icount | icount `shift=0,sleep=off,align=off` | icount overhead vs TCG | total vs native |
|---|---:|---:|---:|---:|
| bench (50 M) | 0.3413 s | 0.3505 s (0.3988, 0.3446, 0.3505) | **1.03×** | **1.74×** |
| wide (10 M) | 0.2184 s | 0.2338 s (0.2338, 0.2270) | **1.07×** | **1.63×** |
| tiny (200 M) | 0.1365 s | 0.3052 s (0.3052, 0.3019) | **2.23×** | **2.51×** |
| sys (200 k) | 0.1616 s | 0.2584 s (0.2640, 0.2584) | **1.60×** | **4.69×** |
| kernel boot + 1 M (total wall) | 1.77–1.85 s | 4.67–4.73 s | **2.6×** | — |
| icount `shift=0` + `-d nochain` | — | 0.761 s | 2.23× of icount | — |

Interpretation of the icount cost: it is **per-TB prologue** (`load icount_decr, sub tb->icount,
branch<0, store`), so it shrinks with TB length — negligible on 26-insn loop bodies, large on
tiny TBs, and kernel boot (lots of interrupts/IO/port exits). It is not a chaining problem.

### shift sweep (why "icount is slow" folklore)

20 M bench iterations, one run each, same everything:

| shift | 0 | 1 | 2 | 3 | 4 | 6 | 8 | 10 | auto |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| wall s | **0.149** | 0.162 | 0.154 | 0.185 | 0.171 | 0.259 | 0.492 | **2.918** | 0.149 |

At `shift=10` virtual time is 1024 ns/insn → virtual 1 ms timer tick every ~1000 guest
instructions → the guest kernel spends most of its time in the timer interrupt. `auto`
is fast because it aligns virtual time to host time, but that is **not deterministic**
(you cannot use it for replay).

Also tested: `-icount shift=0,sleep=on,align=off` → 4.91/4.93 s boot and the two runs'
guest TSC/MONO differ, so **sleep must be off**.

### (c) Deterministic time without icount?

1. **Plain TCG (no icount) is not deterministic.** 3 runs of the same workload with
   `clocksource=tsc`: guest `TSC` read pairs were
   `5668168057..5702352662`, `5710639188..5739956853`, `5752784180..5774043795`
   and `MONO`/`REAL` also differed. TCG derives TSC/timers from host time; guest
   `rdtsc`/`CLOCK_MONOTONIC`/`CLOCK_REALTIME` all differ.
2. **QEMU record/replay does not avoid icount** — it is built on it:
   `replay/replay.c:331` calls `error_report("Please enable icount to use record/replay")`
   when `!icount_enabled()`; and `-rr` is a sub-option of `-icount` (QEMU rejects
   `-rr` standalone: "invalid option"). Tested record+replay at `shift=0`:
   record and replay produce identical `BENCH_END`, `TSC`, `MONO`, `REAL`
   (`TSC 1118116246 1144136956`, `MONO 0.775259711 0.801280770`). SMP is blocked for
   replay (`system/vl.c` `replay_add_blocker("smp")`), as noted in the VMM route report.
3. **Block-boundary virtual TSC / deterministic interrupt delivery** is exactly what icount
   implements: `gen_tb_start()` subtracts `tb->icount` from `neg.icount_decr`, branches to
   `exitreq_label` when the budget goes negative, and the main loop refills the budget /
   delivers timers only at TB boundaries. Its measured cost is what we quote above
   (1.0–1.15× on normal loops, 2.2× on 4-insn loops). A coarser TB-counter variant would
   pay the same per-TB prologue and lose instruction-exactness; we did not find a cheaper
   mechanism in stock QEMU.

**Decision:** there is no need to go "without icount". The configuration that gets both is:

```
-accel tcg,thread=single -smp 1
-icount shift=0,sleep=off,align=off
-rtc base=2000-01-01T00:00:00
-cpu qemu64,-rdrand,-rdseed
-append "... nokaslr random.trust_cpu=off clocksource=tsc nowatchdog"
```

Measured end-to-end determinism of that config: **5/5 runs identical** workload hash
`124d9ba89c81c981`, `TSC 1118012210 2418761757`, `MONO 0.775156426 2.075912088`,
`REAL 946684804.670105667 946684805.970861329`; `record` + `replay` also match. (Guest
"speed" is virtual: with `shift=0` the virtual clock advances ~1.3 s per 0.35 s host wall
on our bench — i.e. the guest sees a clock faster than real time; that is the intended
deterministic clock and is fine, as long as you don't use `sleep=on`.)

## 3. Caveats

- Numbers are for QEMU **8.2.2** (Ubuntu 24.04 package as installed on egress-a/b) and a
  single-vCPU Alpine guest with an FTLC static `/init`; the host is a KVM guest on an EPYC.
  Absolute ratios will move on other hosts/QEMU builds, but the mechanism (no chaining loss;
  per-TB prologue; shift=0 vs shift=10; sleep=off) is in the source.
- `misc.c` "mem" (400 MB `memcpy`-like copy in the FTLC libc) showed a **13×** icount penalty
  (TCG 0.97 s, icount 13.2 s) while a hand-written 64-bit word copy loop showed **4.6×**
  (TCG 0.26 s, icount 1.18 s) and inline `rep movsb` was slow in both modes (14 s / 14.7 s).
  We did not root-cause the FTLC libc memcpy path; treat that one as a warning that
  memory-heavy guest code can still be disproportionately hurt by icount. No TB-chaining
  issue was observed anywhere.
- `tiny` benchmark native ratio is close to 1.0 because the loop is small/vectorised hot
  code; the more representative mixed loop is `bench` (1.70×).

## 4. Files

- `src/bench.c` — main mixed workload; reads iteration count from the `-- N` kernel arg;
  prints work hash, guest TSC/MONO/REAL via `syscall(169)` poweroff.
- `src/shapes.c` — tiny-TB vs wide-TB loops.
- `src/misc.c`, `src/rep.c` — syscall / memcpy / `rep movsb` probes.
- `src/runmeas.py`, `src/matrix.py`, `src/shapes_run.py`, `src/misc_run.py`,
  `src/rep_run.py`, `src/extra.py`, `src/proto.sh` — host-side harnesses.
- `src/mkinitrd*.sh` — cpio.gz builders.
- `results/matrix_speed.json`, `results/matrix_shift.json` — raw JSON from the runs.

## 5. One-line answer for the Captain

**Use `-icount shift=0,sleep=off,align=off` (vCPU1, thread=single, fixed rtc, clocksource=tsc,
nokaslr, cpu without rdrand/rdseed): it is ~1.7× native on a mixed compute loop (plain TCG
~1.7×), ~1.02–1.07× of plain TCG on normal/long TBs, ~2.2× on tiny TBs, ~2.6× on boot;
5/5 runs byte-identical guest time. Plain TCG without icount is nondeterministic; QEMU
record/replay requires icount; shift=10 is the 20× slowdown trap, not chaining.**

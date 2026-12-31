# qemu — deterministic QEMU TCG configuration + snapshot/time travel + devices

## KVM deterministic guest template

`kvm-deterministic-guest.sh` — KVM, single vCPU, patched 6.12.99 guest kernel with the
A4 effect stack (vDSO→syscall, seeded RNG, raw-tp clock, syscall-boundary `time()` hook,
sleep-skip, sched_ext FIFO) and **`mitigations=off pti=off`** on the cmdline. Measured
full stack: 0.62× host native (light stack 0.39×) vs ptrace 46.5–52.4× and seccomp
23.4–26.9× (`../speed/RESULTS.md`, layering in `../speed/LAYERS.md`).

## Device determinism (timers, block, net, serial, keyboard)

Timers are deterministic with icount alone (TSC / HPET / acpi_pm, 2/2 identical). Block
needs a `blkreplay` wrapper, network needs `filter-replay`, serial and keyboard input are
automatic under rr. **Trap:** `-icount shift=10,sleep=off` + `rr=record` silently drops
all async external input (network 0/3, serial 0 bytes, keyboard 0 events) and stalls the
ATA probe — with any input device in play use `shift=auto` or `sleep=on`. Table, per-face
commands and measurements: [`devices.md`](devices.md), raw logs and drivers in `b3/`.

## Snapshot + time travel (single-vCPU, patched QEMU 8.2.2)

With the two-patch QEMU build in `b/qemu-8.2.2-detsim-b.patch`, record/replay supports
mid-run `savevm`/`loadvm`: `replay_can_snapshot()` returns true in PLAY mode, and the KVM
vapic TPR report is skipped under replay. Measured: `H_record == H0 == H1 == H2`. It is
single-vCPU only, needs QEMU built from source with the patch, and `loadvm` must be sent
after QMP `stop`. Full build + QMP usage + caveats: [`snapshot-time-travel.md`](snapshot-time-travel.md).

## The one configuration that works

```
qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 \
  -display none -no-reboot -nodefaults -monitor none \
  -rtc base=2000-01-01T00:00:00 \
  -kernel vmlinuz-virt -initrd initrd.cpio.gz \
  -cpu qemu64,-rdrand,-rdseed -net none -serial stdio \
  -icount shift=0,sleep=off,align=off \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init"
```

Measured on QEMU 8.2.2, single-vCPU Alpine guest (`b2/README.md`):

- 5/5 runs byte-identical guest-visible time + workload hash; record/replay round-trip matches.
- `-icount shift=0,sleep=off,align=off` costs ~1.02–1.07× of plain TCG on normal loops
  (the "icount breaks TB chaining" premise is false on 8.2.2 — source: `translator_use_goto_tb`
  only checks `CF_NO_GOTO_TB`).
- `shift=10` is the 20× slowdown trap (virtual 1 ms tick every ~1000 instructions).
- `sleep=on` is **not** deterministic (guest TSC differs run to run); plain TCG without
  icount is not deterministic; QEMU record/replay requires icount and refuses `smp>1`.

Directories:

- `b/` — lane B experiments (`exp*.py`, `exp*.sh`, `probe.go`): the first QEMU TCG
  determinism probes and the snapshot/time-travel work (`exp3h.py`,
  `qemu-8.2.2-detsim-b.patch`, see `report.md` §4).
- `b2/` — lane B2: bench/matrix harness (`src/`), raw JSON results (`results/`), and the
  full write-up of the numbers above (`b2/README.md`).
- `b3/` — lane B3: device determinism (`README.md`, `src/` guest init + drivers,
  `logs/` 31 raw serial logs, `b3-logs.tgz`); summary is `devices.md`.

`b2` workloads are FTLC-built (`-O2 -mno-avx -mno-avx2` because the `qemu64` CPU model has
no AVX). Run `b2/proto.sh speed|det|raw` or the `matrix*.py` scripts on a machine with QEMU.

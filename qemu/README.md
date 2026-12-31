# qemu — deterministic QEMU TCG configuration + snapshot/time travel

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

`b2` workloads are FTLC-built (`-O2 -mno-avx -mno-avx2` because the `qemu64` CPU model has
no AVX). Run `b2/proto.sh speed|det|raw` or the `matrix*.py` scripts on a machine with QEMU.

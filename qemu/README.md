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
  icount is not deterministic; QEMU record/replay requires icount and (upstream) refuses
  `smp>1` — lane D lifts that block, see below.

## SMP record/replay (lane D, patched QEMU 8.2.2)

`qemu-8.2.2-detsim-d-smp-replay.patch` removes the `smp` replay blocker and adds a
recorded `EVENT_SWITCH_CPU` event, so `-smp 2` record → replay reproduces the record
hash exactly (`H_record == H_replay1..3`, identical vCPU-switch icounts). Measured on
`-smp 2 -icount shift=8,sleep=off,align=off` with the Go probe, on the short run and on
a 10× longer one; `-smp 1` record/replay still matches. No APIC pending-state
serialisation is involved — the vAPIC state is rebuilt by deterministic re-execution.
Patch, the three fixes it carries and the measurements: [`d/README.md`](d/README.md).

Directories:

- `b/` — lane B experiments (`exp*.py`, `exp*.sh`, `probe.go`): the first QEMU TCG
  determinism probes and the snapshot/time-travel work (`exp3h.py`,
  `qemu-8.2.2-detsim-b.patch`, see `report.md` §4).
- `b2/` — lane B2: bench/matrix harness (`src/`), raw JSON results (`results/`), and the
  full write-up of the numbers above (`b2/README.md`).
- `b3/` — lane B3: device determinism (`README.md`, `src/` guest init + drivers,
  `logs/` 31 raw serial logs, `b3-logs.tgz`); summary is `devices.md`.
- `d/` — lane D: SMP record/replay (`qemu-8.2.2-detsim-d-smp-replay.patch`,
  `README.md` with the three fixes and the hashes, `run_smp_replay.sh`, `smp_probe.go`).

`b2` workloads are FTLC-built (`-O2 -mno-avx -mno-avx2` because the `qemu64` CPU model has
no AVX). Run `b2/proto.sh speed|det|raw` or the `matrix*.py` scripts on a machine with QEMU.

## Snapshot tree (detsim-tree)

The minimal multiverse on the single-vCPU icount guest: cold boot (`boot`) → QMP `stop` +
`savevm fork` (`fork`) → one leaf per branch, each a **fresh QEMU process** that `loadvm fork`
and receives a different console input over the unix-socket serial chardev.

`tree/` holds:

- `detsim-tree` — the manager CLI (Python stdlib): `build | list | show | path | replay | direct | verify`.
  Tree is `tree.json` (nodes carry `kind/parent/edge/hash`); the snapshot lives in `disk.qcow2`.
  Leaves are named with repeatable `--leaf NAME=INPUT` (default `leaf-a=alpha`, `leaf-b=beta`).
- `treeguest.go` — static Go `/init`: prints `TREE_READY H0=<sha256>`, reads one line from
  `/dev/ttyS0`, prints `TREE_LEAF input=<line> H=<sha256(H0+input)>`, powers off.
- `build-initramfs.sh` — builds `initramfs.cpio.gz` from `treeguest.go` and fetches `vmlinuz-virt`.
- `acceptance-egress-b.txt` — the clean-build transcript from egress-b.

Run (needs Go + `cpio` + `curl`, and the patched QEMU 8.2.2 built from
`qemu-8.2.2-detsim-b.patch`; `--qemu` defaults to `~/qemu-8.2.2/build/qemu-system-x86_64`):

```sh
cd qemu/tree && ./build-initramfs.sh          # initramfs.cpio.gz + vmlinuz-virt
./detsim-tree build  t                        # 4-node tree
./detsim-tree list   t                        # boot / fork / leaf-a / leaf-b
./detsim-tree path   t leaf-a                 # boot -> fork -> leaf-a
./detsim-tree replay t leaf-a                 # fresh QEMU loadvm fork + re-deliver input -> MATCH
./detsim-tree direct t leaf-a                 # cold boot straight through with the input -> MATCH
./detsim-tree verify t                        # rebuild and compare every node hash -> 4/4 identical
```

Measured on egress-b (2027-01-01, QEMU 8.2.2 + b patch, Alpine `vmlinuz-virt`,
`-icount shift=10,sleep=off,align=off`): `build` 41 s → 4 nodes
(`boot`/`fork` `9721294f6f3b984a…`, `leaf-a` `1471107946c40095…`, `leaf-b` `0116bf502d00827e…`);
`verify` **4/4 identical**; `replay` leaf-a / leaf-b **MATCH** (0.34 s / 0.28 s);
`direct` cold boot with the same input **MATCH** for both leaves; `tree.json` sha256
`8c208971a0ae12b172db73043b60598be2571047719cddd558353ada5678a2d8` is byte-identical across
independent builds (same on detsim-box and egress-b).

Caveat: the tree runs icount **without** rr because QEMU 8.2.2's `replay_input_event()`
drops host-injected input in `REPLAY_MODE_PLAY` (`replay/replay-input.c`); a small
replay-mode injection patch would be needed for rr branching. The patched binary is the one
used, and savevm/loadvm crosses processes (vmstate in the qcow2 disk).

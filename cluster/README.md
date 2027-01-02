# cluster/ — multi-node deterministic lockstep

Two nodes (and N nodes) under one shared logical clock. Every timestamps,
random draw and packet decision is a pure function of the seed; same seed →
same per-node trace hash, on every arm.

- **Arm B — single-process cluster** (`multid sim`): N deterministic nodes in
  one process under one virtual-nanosecond event heap (FoundationDB-style).
- **Arm A — socket lockstep** (`multid coord` + N × `multid node`): a shared
  logical-clock coordinator drives separate node processes over a Unix socket.
- **QEMU arm** (`cmd/guestd` + `scripts/coord_qemu.cpp`): the same node code as
  `/init` inside real QEMU TCG guests, gated step-by-step with QMP `stop`/`cont`.
- **Control** (`wallmulti`): wall clock + real UDP; same protocol, diverges.

The node kernel (`internal/node`, `internal/dkernel`) contains only the
deterministic pieces: virtual clock (ns supplied by the scheduler), per-node
SplitMix64 stream, FNV-1a 64 + SHA-256 trace hash, seeded link model
(`delay = 200–800 µs`, `loss = 20%`, keyed by `seed, src, dst, pkt`). No node
ever reads wall time or the OS RNG.

## Single-process vs socket-lockstep equivalence

`./wb multi --verify --nodes 2 --seed 7 --end-ms 10` builds on the same seed,
runs `multid sim` and `scripts/run_lockstep.sh` (socket-lockstep coordinator +
node processes), parses every `NODE_HASH arm=... node=N fnv1a=...` line, and
asserts the per-node FNV hashes are identical. It is wired into CI. The
equivalence range is the deterministic node state machine, logical clock,
seeded RNG and seeded link model; QEMU boot/device state, real network stack and
wall-clock timing are outside this assertion (covered by the measured QEMU arm).

## QEMU arm protocol

- Guest: `guestd` (linux/amd64 static `/init`) opens `/dev/ttyS1`, a QEMU
  chardev socket to the coordinator; JSON lines carry commands and results.
- Clock boundary: each step command carries a shared virtual timestamp
  (`at`). The guest spins on its icount-backed `CLOCK_MONOTONIC` until its
  local virtual clock reaches `at`, then executes the deterministic node step.
- Gate: the coordinator sends QMP `cont` before each step, reads the guest's
  `out` message, then QMP `stop`. Idle guests do not burn virtual time.
- The guest reports its own event trace and hash; the coordinator records the
  received trace lines, re-hashes them independently and checks equality.
- Guest config: `-machine pc -accel tcg,thread=single -smp 1 -m 512
  -icount shift=10,sleep=off,align=off`, `-rtc base=2000-01-01T00:00:00`,
  `-cpu qemu64,-rdrand,-rdseed`, `nowatchdog nokaslr clocksource=tsc`.
- Network is modelled by the coordinator (deterministic drop/delay); the
  guest-coordinator link is a serial chardev socket, not virtio-net.

## Fault injection

Deterministic fault plan shared by sim and QEMU coordinator: during a virtual
window, packets sourced from a chosen node are dropped with a chosen
probability (`100` = link down).

```sh
# in-process arm
./bin/multid sim --nodes 2 --seed 7 --end-ms 100 \
  --fault-node 1 --fault-pct 100 --fault-from-ms 20 --fault-to-ms 40

# QEMU arm (identical flags on coord_qemu.cpp / scale.cpp / verify.cpp)
./bin/coord_qemu --nodes 2 --seed 7 --end-ms 100 \
  --fault-node 1 --fault-pct 100 --fault-from-ms 20 --fault-to-ms 40
```

Measured (seed=7, N=2, 100 ms, node 1 link down 20–40 ms):
`sent=311 delivered=231 dropped=78`, node0 `57fa697f43296147` (784 events),
node1 `f0d8b8ad6cee1c3c` (822 events) — QEMU and sim hashes are byte-identical.
Verified on egress-a with `scripts/verify.cpp --nodes 2 --seed 7 --end-ms 100
--fault-node 1 --fault-pct 100 --fault-from-ms 20 --fault-to-ms 40` (sim1 =
sim2 = qemu1 = qemu2 for both nodes, RESULT: PASS).

## Cluster time travel (savevm / loadvm)

At a chosen scheduler step the coordinator stops both guests, QMP `savevm cp1`
writes each guest's vmstate into a small qcow2 disk, and the coordinator copies
its own event heap/tie/stats/log-prefix state. It then runs branch A to the end.
After that it `loadvm cp1`s both guests back to the checkpoint, restores the
coordinator state, and replays branch B to the end. Both branches are compared
with each other and with the straight-through run (the simulator baseline).

```sh
# one arm directly
cd cluster && ./bin/coord_qemu --nodes 2 --seed 7 --end-ms 100 \
  --kernel .cache/vmlinuz-virt --snapshot-step 200
# or with the baseline + double-run check
make cluster-time-travel
```
Measured (N=2, seed=7, 100 ms, checkpoint at step 200): branch A = branch B =
straight run for both nodes — node0 `b2b18f948506aecf` (856 events), node1
`c8bfd227930b75cd` (855 events); `TIME_TRAVEL_RESULT PASS`, wall 26.8 s.

## Measurements

| arm | nodes | seed | horizon | result |
|---|---|---|---|---|
| sim | 2 | 7 | 100 ms | node0 `b2b18f948506aecf`, node1 `c8bfd227930b75cd`; 10/10 repeats identical |
| socket lockstep | 2 | 7 | 100 ms | same hashes; 10/10 repeats; ~20 ms wall |
| QEMU (2 guests) | 2 | 7 | 100 ms | same hashes, 2/2 runs; 449 steps, 323 sent / 266 delivered / 57 dropped; ~8 s boot, ~17–18 s wall |
| QEMU (1 guest) | 1 | 7 | 20 ms | `302c0059353e26e8`; 2/2, == sim |
| QEMU (2 guests) | 2 | 7 | 10 ms | `06fcc701db402c77` / `536227fbce5f38e5`; 2/2, == sim |
| QEMU (2 guests, seed control) | 2 | 8 | 10 ms | `e8fc69f2bd2a3e62` / `e56a2afa32a36124`; differs, == sim |
| QEMU (4 guests) | 4 | 7 | 10 ms | `0341027e1c002112` / `3aeef91237d565bf` / `e68b8d54e2f4c748` / `567b191afb33050c`; 2/2, == sim |
| QEMU (8 guests) | 8 | 7 | 100 ms | 8/8 hashes == sim (`85623f65…`, `779a0a20…`, `ba9fc95c…`, `46f8c30d…`, `4fa3e17c…`, `3e7a9b62…`, `5eef7609…`, `8e979ccd…`); 1793 steps, ~38.7 s wall, peak QEMU RSS 2093 MB |
| QEMU (8 guests) | 8 | 7 | 1000 ms | 8/8 hashes == sim (`d5dc904692e0cb07`, `c853c20061f3154d`, `3edc2ff6edd1014e`, `b9f72e5945bc1de4`, `8727f80c96e46784`, `436cca46dd935328`, `d74b8416f5d04004`, `485d7591a54c7983`); 17,804 steps, 13,075 sent / 10,527 delivered / 2,542 dropped; boot 7.1 s, wall 326.3 s; peak QEMU RSS 2496.3 MB, coord 23.5 MB |

Wall-clock control (two OS processes, wall time + real UDP, same seed): all
four hashes over two runs differ (client `b1dd21346baa54c6` vs
`acedb29b7d835673`; server `def8a7430ba5c758` vs `12c02bccca8a5823`); first
TX offset 310.795 ms, first RTT 329 µs vs 279 µs.

## Run it

```sh
# from the repository root
make cluster-test          # Go unit tests: same-seed, seed sensitivity, N=4/8 scaling
make cluster-verify        # builds, fetches kernel if missing, N=2 10 ms twice + sim check
make cluster-build         # binaries + guestd initramfs
make cluster               # build + tests

# larger / longer runs
cd cluster
./bin/multid sim --nodes 8 --seed 7 --end-ms 1000 --out out/sim8_1000
./bin/scale --nodes 8 --seed 7 --end-ms 1000 --out out/scale8_1000 --kernel .cache/vmlinuz-virt
# time travel (also `make cluster-time-travel` from repo root)
./bin/verify --nodes 2 --seed 7 --end-ms 100 --kernel .cache/vmlinuz-virt --time-travel-step 200
```

`scripts/get_kernel.sh` downloads Alpine `vmlinuz-virt` (6.6.x, ~10.8 MB) into
`cluster/.cache/` if missing; `WB_KERNEL` overrides the path. CI runs
`.github/workflows/cluster.yml` (C++ lockstep_test + QEMU N=2 10 ms verify on
ubuntu-latest, QEMU + cpio installed).

## Files

- `internal/dkernel/` — SplitMix64 stream, FNV-1a trace, constants
- `internal/node/` — deterministic node state machine + seeded link model
- `internal/sim/` — shared-clock event scheduler + fault plan + tests
- `cmd/multid/` — `sim`, `coord`, `node`, `wallmulti` modes
- `cmd/guestd/` — linux/amd64 `/init` guest actor (serial JSON over ttyS1)
- `scripts/coord_qemu.cpp` — QEMU guest coordinator (QMP stop/cont, shared clock, faults)
- `scripts/verify.cpp`, `scripts/scale.cpp` — hash comparison and scale/memory runner
- `scripts/run_lockstep.sh`, `scripts/matrix.sh`, `scripts/run_wall.sh` — local helpers
- `scripts/get_kernel.sh` — Alpine kernel fetcher
- `.github/workflows/cluster.yml` — CI minimal scale (N=2, 10 ms)


## Cloud Hypervisor arm (2027-01-02)

`src/coord_ch.cpp` + `src/guestd_ch.cpp` run the same lockstep protocol on Cloud
Hypervisor guests: guest↔coordinator over the virtio console (`--console socket=<path>`,
`/dev/hvc0`), gating with `PUT /api/v1/vm.pause` / `vm.resume`, time travel with
`PUT /api/v1/vm.snapshot` + `cloud-hypervisor --restore` (`serial_file`/`console_socket`),
shared deadline from the `detsim_eff` virtual clock (mask 1) instead of QEMU icount.
Kernel: patched 6.12.99 with `CONFIG_X86_X2APIC=y` (needed for multi-vCPU under CH);
initrd: busybox + `detsim_eff` + `guestd_ch`.

Measured on egress-a (seed 7), all equal to the in-process simulator and the QEMU pins:

| arm | steps | hashes | CH wall |
|---|---:|---|---:|
| N=2, 10 ms | 44 | `06fcc701db402c77` / `536227fbce5f38e5` | 1.3 s |
| N=2, 100 ms | 449 | `b2b18f948506aecf` / `c8bfd227930b75cd` | 3.78 s (boot 1.01 s) |
| N=2, 100 ms, fault node 1 100 % 20–40 ms | 414 | `57fa697f43296147` / `f0d8b8ad6cee1c3c` | 3.52 s |
| N=8, 100 ms | 1793 | all 8 equal sim (`85623f65…` … `8e979ccd…`) | 13.32 s (boot 1.41 s) |
| N=2, 100 ms time travel (snapshot at step 100) | 449 | branchA = branchB = straight run, `TIME_TRAVEL_RESULT PASS` | 7.05 s |

Compare QEMU TCG: 2 guests boot ~8 s, N=2 100 ms ~17–18 s, time travel 26.8 s; N=8 100 ms
~38.7 s. Details and the `/proc/uptime` virtual-clock patch: `docs/microvm-route.md`
§§11–12. Devices beyond virtio: `docs/microvm-devices.md`.

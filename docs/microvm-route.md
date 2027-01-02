# MicroVM route — Cloud Hypervisor (and Firecracker) with the patched deterministic kernel

Measured 2027-01-02 on `egress-a` (8 vCPU AMD EPYC, KVM / AMD SVM, Ubuntu 24.04,
host kernel 6.18.0-boxd7). Guest kernel: our patched Linux 6.12.99
(`bzImage.612.crng`, sha256 `1c5637b76c230a95…53118e7b`: vDSO patch, kernel
deterministic RNG, eBPF clock/effect layer, sched_ext FIFO); workload: the FTLC
`target bench` 500k-op loop (6 syscalls/op = 3 M syscalls).

**Verdict: Cloud Hypervisor on KVM is the new "full machine" route.** Same numbers as
QEMU+KVM (slightly faster, 0.40× native), 2× faster boot than QEMU, a 190 MB sparse
snapshot taken in ~0.1 s and restored in ~0.16 s, and fork-from-snapshot keeps the
deterministic hash: both restored branches and the straight run give
`RESULT checksum=3d2bd145c21fde29`. Deterministic pins A4 seed1 / seed2 / TTL match
100/100, 50/50 and 50/50 inside the microVM. Firecracker v1.19.0 also boots the
kernel and supports snapshot/restore with the same hash, but its boot was much slower
here (guest uptime 1.68 s at workload start vs 0.55 s on CH) and its snapshot is a
full 1 GiB mem file; Cloud Hypervisor is the pick. QEMU TCG stays the fallback for
hosts without KVM.

## 1. Setup

- VMM binaries (single static files): Cloud Hypervisor **v55.0**
  (`cloud-hypervisor-static`, 7.7 MB), Firecracker **v1.19.0** (release tarball).
  Both on `egress-a` at `~/mv/bin/cloud-hypervisor` and
  `~/mv/release-v1.19.0-x86_64/firecracker-v1.19.0-x86_64`.
- Guest images (existing, unchanged): `~/wbspeed/bzImage.612.crng` (6.12.99),
  `~/wbspeed/initrd612.cpio.gz` (bench lane, sha256 `f2ae4dbeecc6493d…ce36276c`),
  `~/wbspeed/initrd_acc612.cpio.gz` (A4/TTL battery lane, sha256
  `dcbf7d2e3a679af9…beddac7b`). No rootfs/disk: initramfs-only guest.
- Kernel config has what both VMMs need: `CONFIG_ACPI=y CONFIG_PCI=y
  CONFIG_VIRTIO_PCI=y CONFIG_VIRTIO_CONSOLE=y CONFIG_SERIAL_8250_CONSOLE=y
  CONFIG_SCHED_CLASS_EXT=y CONFIG_BPF_KPROBE_OVERRIDE=y`. **One more is needed for
  multi-vCPU under Cloud Hypervisor: `CONFIG_X86_X2APIC=y`** — the original
  `bzImage.612.crng` has it off, so CH's x2APIC MADT entries are ignored
  (`ACPI: x2apic entry ignored`, `smpboot: Total of 1 processors activated`) and the
  guest comes up with 1 CPU even with `--cpus boot=4`. We rebuilt the same tree with
  the flag on: `~/mv/bzImage.612.x2apic` (sha256
  `1f02625b5a17da06…10873c8f`); single-CPU pins are unchanged (3/3
  `ccaf76fe843c8580`) and 4 vCPUs then appear (nproc=4).

Cloud Hypervisor command (bench lane):

    cloud-hypervisor --kernel bzImage.612.crng --initramfs initrd612.cpio.gz \
      --cmdline "console=ttyS0 rdinit=/init panic=-1 quiet mitigations=off pti=off \
        nokaslr random.trust_cpu=off clocksource=tsc nowatchdog ds.seed=1 \
        ds.mask=45 ds.scx=1 ds.ops=500000 detsim_rng.seed=1" \
      --cpus boot=1 --memory size=1024M --serial tty --console off

Firecracker config JSON: same `boot_args`, `machine-config: {vcpu_count: 1,
mem_size_mib: 1024}`, `drives: []`, serial to stdout, then
`firecracker --config-file fc.json`.

## 2. Speed: boot and the 500k-op bench

Interleaved 4-rep session, same kernel/initrd, same box (host native = same FTLC
binary on `/dev/shm`; its checksums vary run to run because it has real time and RNG):

| arm | bench phase (500k ops) | whole run wall (boot+bench+exit) | guest uptime at bench start | vs native |
|---|---:|---:|---:|---:|
| host native (`/dev/shm`) | 1.695 s (1.67–1.72) | — | — | 1.00× |
| QEMU + KVM | 0.6925 s (0.68–0.71) | 2.713 s | 1.12–1.13 s | 0.41× |
| **Cloud Hypervisor v55.0** | **0.6775 s (0.67–0.69)** | **1.535 s** | **0.53–0.54 s** | **0.40×** |
| Cloud Hypervisor, boot only (ops=0) | — | 0.95–1.08 s | 0.56–0.59 s | — |

Time ratio `T_guest/T_native`, lower = better: **0.40× native, i.e. 2.50× faster than
native**, 2 % faster than QEMU+KVM on the bench and 1.77× faster end-to-end (boot is
~2× faster). The guest bench checksum is `3d2bd145c21fde29`, identical to the QEMU+KVM
full-stack value, so speed was gained without changing the deterministic result.

Firecracker v1.19.0 (same kernel/initrd): bench phase **0.71 s** (guest uptime 1.68 →
2.39 s), checksum `3d2bd145c21fde29`, but whole-run wall **4.4–4.5 s** because its
boot is slower here (guest uptime 1.68 s at workload start vs 0.55 s on CH). Correct
result, not the speed pick.

## 3. Determinism inside the microVM

Battery on `bzImage.612.crng` + `initrd_acc612.cpio.gz`, mask 13 + sched_ext + kernel
RNG (`ds.seed=S … detsim_rng.seed=S`), 4 guests in parallel, serial captured:

| battery | runs | result |
|---|---:|---|
| A4 workload, seed 1 | 100 | **100/100** `TRACE n=96 hash=ccaf76fe843c8580 date=1700001000` |
| A4 workload, seed 2 | 50 | **50/50** `TRACE n=96 hash=7324d7c671fed1c5 date=1700002000` |
| TTL workload, seed 1 | 50 | **50/50** `TTL ok=1 loops=595 bad=0 ns_ok=1 abs_ok=1 hash=162380f3d28e8884` |
| A4 seed 1, mask 45 (bit 32 clock fast path) | 20 | 20/20 `ccaf76fe843c8580` |

These are the same pins the QEMU/KVM lane produces. Boot-to-boot memory map / ACPI
differences from the VMM do not leak into the trace.

### Where a VMM can break determinism (what we observed)

- **RNG seeding: relies on our kernel patch.** With the clock/fmod effects on but
  *without* `detsim_rng.seed` (no RNG patch active), two CH boots gave different
  checksums (`38210fba939958cb`, `1cd9f2e926a73cd2`). CH attaches no virtio-rng by
  default, so the guest CRNG is seeded from host timing/RDRAND. With the kernel RNG
  seed everything is stable; no VMM-side entropy source is involved.
- **TSC / wall time is not part of the snapshot.** After restoring a CH snapshot the
  guest's `rdtsc`/`/proc/uptime` jump to the host's current time: two restores of the
  same snapshot printed `GUEST_T0=2.08` and `GUEST_T0=3.55`. Anything that reads TSC
  or `/proc/uptime` directly (or kernel timer code not covered by the effect layer)
  is host-timed, before or after restore; the deterministic clock is the
  syscall-boundary hook, which is why the workload hash is stable.
- **Guest-side fork count leaks into the seeded RNG.** Our first fork test failed
  (both branches gave different hashes) because the init's wait loop used
  `$(cut -d. -f1 /proc/uptime)`, forking a subshell per iteration; the restored
  branches exited their wait loops after different numbers of iterations and hence
  forked different numbers of children before starting `target`. The per-task RNG key
  derives from the parent's fork sequence (`detsim_rng_fork`), so the workload got
  different streams. A fork-free `read t rest < /proc/uptime` loop fixed it and all
  restores then matched the straight run. This is an init-script hazard, not a VMM
  property, but it is exactly the kind of thing the microVM route must forbid in
  guest inits.
- **Virtio devices: none attached in this lane, untested.** Only the ISA 16550 serial
  console is used (`--console off`, no virtio-blk/net/rng/fs). Device completion
  timing and interrupt order would need verification before attaching any virtio
  device to a deterministic guest; the single-vCPU + sched_ext FIFO setup serializes
  user tasks, but device IRQs are still host-timed.
- **Memory layout:** `nokaslr` is on the cmdline; CH's e820/ACPI layout is stable
  across boots (100/50/50 identical hashes). The snapshot stores the 1 GiB guest RAM
  plus a small `state.json` (30 KB) and `config.json`.

## 4. Snapshot, restore, fork

Cloud Hypervisor API (`--api-socket /tmp/ch.sock`, `PUT /api/v1/…`); pause 8–10 ms,
snapshot 72–134 ms. Snapshot dir = 1 GiB sparse `memory-ranges` (189 MB on disk),
30 KB `state.json`, 819 B `config.json`.

Guest init for the fork experiment: after boot and mounting, prints `=== ready ===`,
waits (fork-free, on `/proc/uptime >= ds.wait`) so the host can snapshot, prints
`=== run ===`, then attaches the effect layer + sched_ext and runs
`target bench <file> 500000`.

    curl --unix-socket /tmp/ch.sock -X PUT http://localhost/api/v1/vm.pause
    curl --unix-socket /tmp/ch.sock -X PUT http://localhost/api/v1/vm.snapshot \
      -d '{"destination_url":"file:///home/boxd/mv/snap1"}'

Restore as a new VM (`.serial_file` is required because the snapshotted VM had
`--serial file=…`; changing serial mode fails validation):

    cloud-hypervisor --api-socket /tmp/chA.sock \
      --restore source_url=file:///home/boxd/mv/snap1,serial_file=/tmp/serA.log,resume=true

Measured (2 snapshots × 2 restored branches):

| step | wall |
|---|---:|
| pause (API) | 8–10 ms |
| snapshot create (API, 1 GiB guest, sparse) | 72–134 ms |
| restore → guest resumes (`=== run ===` seen on serial) | 155–177 ms |
| restore → workload finished + VM exit (includes 0.68 s bench) | 1.36–1.44 s |
| restore, `memory_restore_mode=copyonwrite` → guest resumes | 157–161 ms |
| restore, `memory_restore_mode=ondemand` | **failed/hung** (no serial output, ~3.8 s then exit) |

Every branch produced `RESULT checksum=3d2bd145c21fde29`; straight runs (no snapshot)
produce the same. So fork-from-snapshot preserves the deterministic trace in CH.

Firecracker, same experiment: pause 6 ms, `PUT /snapshot/create` 1173 ms (1 GiB
non-sparse `mem` + 14 KB `state`), restore via `PUT /snapshot/load` → RESULT 1.45 s,
both branches `3d2bd145c21fde29`, equal to its straight run.

## 5. Honest gaps / what is not measured

- Single vCPU only (`-smp 1` / `vcpu_count: 1`). Multi-vCPU determinism in a
  microVM (sched_ext + SMP ordering) is untested; the ARM64/MT parity work is still
  on QEMU HVF.
- No virtio devices tested (no disk, network, virtio-rng, vsock, virtio-fs). The
  guest is initramfs-only. Any real app image needs a disk or fs device and its
  IRQ/completion behaviour has to be checked against the pins.
- Restore-mode `ondemand` did not work for us; `copy` and `copyonwrite` do.
- No CLI helper (`ch-remote`) is shipped with the static binary: the API is driven
  with `curl --unix-socket` (the endpoint prefix is `/api/v1/…`; `/vm.pause` returns
  404).
- The TSC jump after restore means guest code that reads `/proc/uptime` or `rdtsc`
  sees host time; the deterministic layer must cover every time source an app
  consumes (as with QEMU). This is the main thing to keep testing when the guest
  grows beyond our test inits.
- Only 6.12.99 was tested here; the 6.18.71 candidate kernel is expected to behave
  the same (same patch set) but was not booted in CH.
- Firecracker works but is slower to boot on this kernel/host and snapshots a full
  1 GiB memory file; not adopted.

## 6. Reproduction

- Scripts on `egress-a`: `~/mv/chrun.sh` (one bench run with wall/guest times),
  `~/mv/chbat.sh` (N parallel battery runs), `~/mv/forktest2.sh` (straight + snapshot
  + two restores with restore latency), `~/mv/ifork/init` (fork experiment init),
  `~/mv/initrd_fork.cpio.gz` (repacked initrd), `~/mv/fc.json`, `~/mv/fcfork.json`.
- Snapshot dirs and FC snapshot files were removed after the measurements (disk is
  at 92 %); scripts and images remain.


## 7. Virtio devices — virtio-blk and virtio-net

Both devices attached to the same CH guest (x2apic kernel). Disk: 32 MiB raw image
`~/mv/disk.img` with a host-written header; NIC: tap `tap-ch0` (192.168.100.1/24 on
the host, static 192.168.100.2/24 in the guest) with a host UDP echo server on port
5555. Workloads are FTLC-built (`~/mv/src/diskwork.c`, `network.c`):
`diskwork` does 500 × (pwrite 512 B → pread → fold bytes) + fsync every 32 ops and
reads the host header at 1 MiB; `network` does 100 synchronous UDP sendto/recvfrom
echo round trips and folds the replies.

| test | result |
|---|---|
| A4 workload (`initrd_acc612`, mask 13 + scx + RNG), disk attached | **10/10** `ccaf76fe843c8580` |
| A4 workload, NIC attached | **10/10** `ccaf76fe843c8580` |
| A4 workload, disk + NIC attached | **10/10** `ccaf76fe843c8580` |
| MT 4 vCPU (`workload_mt` mode 2), disk + NIC attached | **5/5** `e26f6da95af64123 oh=37788dc3beda20f5` |
| `diskwork 500` with virtio-blk (4 runs same image + 1 after regenerating the image) | **5/5** `DISK ops=500 hdr=64 hash=50b3b95e3c5a35d4` |
| `network 100` over virtio-net + tap + host UDP echo | **4/4** `NET n=100 hash=d73038b7a4ce921b` |

So with the effect layer attached, virtio-blk and virtio-net do not perturb the pins,
and simple blocking disk/network workloads are byte-identical across boots. What this
does **not** cover: asynchronous device completions racing a multi-threaded workload
(IRQ timing is still host-driven), and cross-guest network delivery (the tap is shared
with the host stack).

## 8. Multi-vCPU — the MT lane inside Cloud Hypervisor

`--cpus boot=4,max=4` with the x2apic kernel and the existing MT initrd
(`~/detsimMT/initrd.cpio.gz`, `workload_mt` 14 threads, `detsched2.bpf.c` seeded
buckets, `taskset -c 1-3`):

| arm | runs | result |
|---|---:|---|
| seed 1 | 30 | **30/30** `TRACE n=168 hash=e26f6da95af64123 oh=37788dc3beda20f5 ord=ADAAAAAACAADBBABAAAADAAAABACADBA` |
| seed 2 | 5 | 5/5 `hash=b24299267c9ba9ad oh=fbb21a5c09de020f` (differs) |
| seed 3 | 5 | 5/5 `hash=13273bc33f1acda9 oh=2f21d0d59c2ec689` (differs) |

The 4-vCPU **MT pin is identical to the x86 QEMU and arm64 values**
(`e26f6da95af64123`, order hash `37788dc3beda20f5`), nproc=4. Without `taskset -c 1-3`
the run is no longer pinned (`eef055d6c46cb17f` once); the init must pin the workload
as on QEMU. Note `--cpus boot=4` alone gave the same hash once the kernel could bring
up all 4 CPUs; `max=4` is kept for the hotplug capacity default.

## 9. Host TSC across snapshot restore: what jumps and can it be virtualised

Probe (`~/mv/src/tscprobe.c`, FTLC) prints `rdtsc`, `CLOCK_MONOTONIC`,
`CLOCK_MONOTONIC_RAW` and `/proc/uptime`; snapshot taken at `=== ready ===` (~0.6 s
guest uptime), restored twice.

| | PROBE (guest uptime, tsc) |
|---|---|
| straight boot, `clocksource=tsc` | 0.61 s, tsc 3.02e9 → 2.00 s, tsc 7.51e9 |
| straight boot, `clocksource=kvm-clock` | 0.54 s → 2.00 s (mono = raw) |
| restore of same snapshot, branch A (immediate) | uptime 3.001, tsc 10.65e9 |
| restore of same snapshot, branch B (~0.5 s later) | uptime 3.54, tsc 13.72e9 |

Both `clocksource=tsc` and `clocksource=kvm-clock` behave the same: after restore the
guest clock **continues from host wall time**, i.e. jumps forward by the time elapsed
between snapshot and restore. The snapshot does contain a KVM clock object
(`snapshot_data.state.clock.Kvm`), but Cloud Hypervisor does not rewind the guest
TSC/KVM-clock to the snapshot instant on restore.

Can it be made virtual? Not from the guest kernel: `rdtsc` is a host register and the
kernel's timekeeping reads the hardware clock; the fix belongs in the VMM (set the TSC
offset / `KVM_SET_CLOCK` on restore — a CH patch or option, not present in v55). What
we already have: the deterministic clock layer hooks `clock_gettime`/`gettimeofday`/
`time` at the syscall boundary (and the vDSO patch forces those into syscalls), so
forks are deterministic as long as the workload does not read `/proc/uptime` or
`rdtsc` directly (that is why all restored branches above matched the straight run).
If a guest needs `/proc/uptime` frozen, the effect layer has to cover it too (a
`fs/proc/uptime.c` patch reporting the effect-layer counter — not implemented here).
Trapping `rdtsc` (CR4.TSD) would fault per call and is not practical.

## 10. Two-node Cloud Hypervisor lockstep — what it needs vs the QEMU path

The QEMU TCG arm (`cluster/`, `scripts/coord_qemu.cpp`) runs one guest per node and a
coordinator that gates each step with QMP `stop`/`cont`, carries the shared virtual
timestamp `at` on a second serial chardev (`/dev/ttyS1`), and spins the guest on its
icount-backed `CLOCK_MONOTONIC` until `at`. Time travel uses QMP `savevm`/`loadvm` per
guest. A 2-node CH pair would replace those pieces like this:

- **Gate:** CH API `PUT /api/v1/vm.pause` / `vm.resume` per VM instead of QMP
  `stop`/`cont`; each pause is ~8 ms (measured), resume via the API.
- **Guest ↔ coordinator channel:** CH has one 16550 serial (`--serial socket=<path>`
  can carry the coordinator protocol on ttyS0) and a virtio-console (`--console
  pty/socket/tty`) plus vsock; the guestd protocol would move to the virtio-console
  (hvc0) or vsock, since the second serial port is not available.
- **Shared clock:** no icount in a KVM guest — the shared `at` must come from the
  deterministic effect layer (`clock_gettime`/`sleep` hooks + vDSO patch, as in the
  A4 stack), so the guest's virtual clock only advances when the coordinator steps it.
  This is already implemented in the kernel lane; `icount` was only the TCG stand-in.
- **Fork / time travel:** CH snapshot (`PUT /vm.snapshot`) + restore replaces QMP
  `savevm`/`loadvm`: per VM ~0.1 s snapshot / ~0.16 s restore (vs ~0.07 s loadvm on
  QEMU), and both branches matched the straight run in our test. Remember the TSC
  jump: the guest clock must be the effect-layer clock, not `/proc/uptime`/`rdtsc`.
- **Network model:** keep the coordinator-modelled seeded links (no real NIC needed
  between guests) — as on the QEMU arm; a real virtio-net pair over a bridge is
  deterministic only for synchronous request/response (measured above), not for
  asynchronous delivery order.
- **What is missing vs QEMU:** no record/replay, no icount virtual-time CPU, no QMP,
  and no built-in second serial chardev. Boot is ~0.5 s per guest (vs ~4 s QEMU TCG),
  so an N-node pair builds its cluster much faster and snapshots/restores ~10× faster.

## 11. Two-node (and 8-node) Cloud Hypervisor lockstep — the QEMU cluster work on the microVM route

`cluster/src/coord_ch.cpp` + `cluster/src/guestd_ch.cpp` implement the lockstep
coordinator on Cloud Hypervisor: each node is a CH guest running `guestd_ch` under
`detsim_eff` (mask 1, virtual clock — no icount), the guest↔coordinator channel is the
virtio console (`--console socket=<path>`, `/dev/hvc0` in the guest), and stepping uses
`PUT /api/v1/vm.pause` / `PUT /api/v1/vm.resume`. Network stays coordinator-modelled.
Kernel: `~/mv/bzImage.612.x2apic`; initrd `/home/boxd/mv/initrd_ch.cpio.gz` (busybox +
`detsim_eff` + `guestd_ch`).

Command (built with FTLC on egress-a):

    ./coord_ch --nodes 2 --seed 7 --end-ms 100 \
      --kernel /home/boxd/mv/bzImage.612.x2apic \
      --initrd /home/boxd/mv/initrd_ch.cpio.gz --out out3

**Every CH arm reproduces the in-process simulator and the QEMU TCG pins bit-for-bit:**

| arm | steps | CH hashes | equals | CH wall |
|---|---:|---|---|---:|
| N=1, 10 ms | 23 | `241941290b249199` | sim | 1.2 s |
| N=2, 10 ms (×2 runs) | 44 | `06fcc701db402c77` / `536227fbce5f38e5` | sim + QEMU pin | 1.2–1.3 s |
| N=2, 100 ms | 449 | `b2b18f948506aecf` / `c8bfd227930b75cd` | sim + QEMU pin | 3.78 s (boot 1.01 s) |
| N=2, 100 ms, fault node 1 100 % 20–40 ms | 414 | `57fa697f43296147` / `f0d8b8ad6cee1c3c` | sim + QEMU pin | 3.52 s |
| N=8, 100 ms (1793 steps, 1307 sent / 1063 delivered / 239 dropped) | 1793 | all 8 equal sim (`85623f65…` … `8e979ccd…`) | sim + QEMU | 13.32 s (boot 1.41 s) |
| N=2, 100 ms time travel (snapshot at step 100, CH snapshot + restore) | 449 | branchA = branchB = `b2b18f948506aecf` / `c8bfd227930b75cd` | straight run | 7.05 s; **`TIME_TRAVEL_RESULT PASS`** |

The time-travel arm calls `PUT /api/v1/vm.snapshot` at step 100, runs branch A to the end,
then respawns both VMs from the snapshot (`cloud-hypervisor --restore
source_url=file://…,serial_file=…,console_socket=…,resume=false`), reconnects the virtio
console and replays branch B; both branches equal the straight run. QEMU's equivalent
(`make cluster-time-travel`, QMP savevm/loadvm) takes 26.8 s and boots 2 guests in ~8 s;
the CH pair boots in ~1 s and the whole time-travel run is 7 s.

## 12. `/proc/uptime` and rdtsc after restore — the kernel-side virtual uptime

The host TSC still jumps after restore (§9); the deterministic clock layer only covers
syscall time. `kernel/a4/src/apply_vclk_patch.cpp` adds a small kernel-side virtual
uptime behind a new config option `CONFIG_DETSIM_VCLK` (default off) and boot arg
`detsim_vclk`: a counter advanced once per `clock_gettime`/`gettimeofday` syscall
(1 tick = 10 ms), and `fs/proc/uptime.c` reports that counter instead of host boottime.
Because the counter lives in guest memory, CH snapshots freeze it with the VM.

Kernel `~/mv/bzImage.612.vclk` (same 6.12.99 tree + `CONFIG_X86_X2APIC=y` +
`CONFIG_DETSIM_VCLK=y`), probe initrd printing `/proc/uptime` before/after a 100 000-call
`clock_gettime` loop, snapshot at `=== ready ===`, two restores:

| run | PROBE_1 | PROBE_2 |
|---|---|---|
| straight, `detsim_vclk` | `0.18` | `1000.20` |
| straight, no `detsim_vclk` | `0.57` | `0.59` (host clock) |
| restore branch A, `detsim_vclk` | — | **`1000.20`** |
| restore branch B, `detsim_vclk` | — | **`1000.20`** |
| restore branch A, without `detsim_vclk` | — | `0.98` |
| restore branch B, without `detsim_vclk` | — | `1.40` |

With the patch `/proc/uptime` is identical across both restored branches and equal to the
straight run; without it the two branches see host elapsed time. Direct `rdtsc` is still
a host register (cannot be virtualised in the guest; needs a VMM TSC offset). The effect
layer's own clock map and this kernel counter are independent: `/proc/uptime` is now
deterministic and snapshot-safe, but its value differs from the `clock_gettime` epoch
unless both are seeded identically.

## 13. Devices beyond virtio (smartNIC, RDMA, GPU)

See `docs/microvm-devices.md`: what Cloud Hypervisor / Firecracker expose today (VFIO
passthrough, SR-IOV VF, vDPA/vhost-user, no upstream virtio-rdma), what each breaks, the
effect-layer answer (device-boundary record/replay, deterministic emulated net/RDMA with
injected latency, device-state snapshots), and the GPU plan (vfio vs vGPU/MIG; replaying
a recorded GPU run on CPU as a device model inside the deterministic guest). What is
testable on egress-a today (vhost-net/TAP, vhost-user, software device models) vs what
needs hardware is listed there too.

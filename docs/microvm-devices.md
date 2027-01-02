# Devices beyond virtio on the microVM route — smartNIC / RDMA / GPU

Design note (2027-01-02). Scope: what Cloud Hypervisor (CH v55.0) and Firecracker
(v1.19.0) can attach beyond virtio (blk/net/console), what each does to
determinism, and what the effect-layer answer looks like. Grounded in the
documented VMM capabilities as of January 2027; the only parts measured here are
virtio-blk/virtio-net on egress-a (see `docs/microvm-route.md` §7).

## 1. What the VMMs expose today

| mechanism | Cloud Hypervisor v55 | Firecracker v1.19 | determinism story |
|---|---|---|---|
| **VFIO PCI passthrough** (`--device path=/sys/bus/pci/devices/...`, iommufd + vfio-cdev by default) | yes; SMMUv3/virtio-iommu variants; GPU (NVIDIA Turing–Lovelace GPUDirect P2P) documented | yes since v1.19.0 (developer preview; `--enable-pci`, IOMMU required, no snapshots while a VFIO device is attached, only MSI-X) | device state is outside the snapshot unless the driver implements VFIO migration v2 |
| **VFIO snapshot/restore** | only for devices with kernel VFIO migration v2 (e.g. Mellanox ConnectX VF bound to `mlx5_vfio_pci`); generic `vfio_pci` is non-migratable; blob stored base64 in the snapshot JSON | no (must unplug before snapshot) | device-side queues/state must be captured byte-for-byte to fork |
| **SR-IOV VF** | via VFIO as above (the VF is just a PCI device); no built-in SR-IOV management | same | shared PF state (RSS keys, VF config, link stats) is not in any VM snapshot |
| **vDPA** (`--vdpa` with vhost-vdpa) | yes, but **not snapshot/restore-supported** (docs: "vDPA devices are not supported" for restore; hotplugged vDPA pins memory) | no | datapath runs in hardware, control path in kernel — not captured |
| **vhost-user** (generic backend, `--user-device`, vhost-user-net/blk/fs) | yes, incl. snapshot/restore with backend state, postcopy migration | vhost-user only for some device types | backend is a host process: its state must be snapshotted too (vhost-user protocol has SET/GET state) |
| **virtio-rdma** | no such device in CH/Firecracker/QEMU mainline; no upstream `virtio-rdma` device standard. RDMA inside a guest today means VFIO/SR-IOV passthrough of a real HCA (mlx5) or a software RDMA stack (siw/rxe over a NIC) | same | none — RDMA is a passthrough or software-over-net problem |
| **virtio-gpu / vGPU / MIG** | no virtio-gpu; GPU = VFIO passthrough of a physical GPU (or mdev/vGPU is not exposed by CH CLI) | no mdev/vGPU support planned; VFIO only | GPU memory + scheduling state is not in the VM snapshot |

Other CH devices relevant to determinism: virtio-balloon, virtio-pmem, virtio-vsock
(connections reset on restore), virtio-iommu, virtio-rtc, input, and generic vhost-user.

## 2. Why each breaks determinism

- **DMA timing and ordering.** A passthrough device DMAs into guest memory on its own
  schedule; completion order relative to guest progress is wall-clock driven. Even with
  a single vCPU the guest sees the same interrupt at a different instruction.
- **Device-side state is not in the VM snapshot.** Queue indices, descriptor rings beyond
  what the driver wrote, firmware state, link counters, RSS indirection, NVMe SMART
  counters, GPU contexts and VRAM live in the device. CH restores only what the driver
  exposes through the VFIO migration v2 protocol (a Mellanox VF can; a GPU cannot).
- **Completion interrupts.** MSI-X vector routing is host-managed; CH rearms eventfds on
  restore, but the device can raise an interrupt immediately on resume, racing the
  restored guest.
- **Hardware RNGs / clocks.** RDRAND/RDSEED, device TRNG, `clock_gettime` via device
  timestamps, GPU clock (SM clock, HBM temperature) all change results.
- **Device-internal scheduling.** GPU block schedulers, NVMe queues, NIC RSS hashing and
  RDMA QP retransmits are non-deterministic by design.

## 3. What an effect-layer answer looks like

The route that keeps the microVM deterministic is the same pattern we applied to
syscalls: **own the boundary, model or record the device, never rely on the hardware**.

1. **Device-boundary record/replay.** Record every MMIO/PIO/queue event the guest makes
   to the device (doorbells, descriptors, MSI-X) and every completion the device returns,
   with its logical time (effect-layer clock, not host TSC), and replay it. This is the
   blkreplay / filter-replay idea from the QEMU TCG work (`qemu/devices.md`), applied at
   the VFIO or vhost-user front. For a virtio device we can do it in the VMM; for VFIO it
   needs a shim in front of the device (or a vDPA/vhost-user backend we control).
2. **Deterministic emulated net/RDMA.** For network/storage the deterministic answer is
   a virtual device owned by the coordinator: the seeded link model (`delay = 200–800 µs`,
   20 % loss, keyed by seed/src/dst/pkt) already used by the lockstep arm, exposed to the
   guest as a virtio-net/virtio-blk or a software RDMA (`siw`/`rxe`) over that NIC. Latency
   and completions come from the virtual clock; loss is a pure function of the seed. This
   is what we measured on virtio-net (synchronous echo 4/4 identical).
3. **Snapshotting device state.** For virtio devices CH already snapshots the device model
   state; for VFIO it needs migration v2 (only some NICs); for vhost-user the backend must
   expose SET/GET state. Anything without a migration protocol cannot be forked — it can
   only be re-created at a clean boundary or recorded.
4. **Seeded RNG at the device.** A deterministic guest must not draw RDRAND/RDSEED; the
   kernel RNG patch already bypasses them. A smartNIC TRNG or GPU RNG needs the same
   treatment (masked or replaced by the seed stream).

## 4. GPU specifically

- **Passthrough vs vGPU/MIG.** CH passes through a whole physical GPU via VFIO (GPUDirect
  P2P for Turing–Lovelace documented); Firecracker v1.19 supports whole-device VFIO as a
  preview without snapshots. vGPU/MIG (mdev) mediation is not a CH CLI feature and
  Firecracker explicitly has no mdev plans (only whole SBDF).
- **CUDA sources of non-determinism** (well known and documented): atomic ordering in
  reductions/scatter, cuBLAS/cuDNN heuristics choosing different kernels for the same
  shape (fixable per release with `CUBLAS_WORKSPACE_CONFIG`, deterministic algorithms and
  no autotuning, but not bit-identical across releases/GPUs), split-K reduction trees,
  NCCL collective ordering, and hardware clocks. Even deterministic flags scope the
  guarantee to one release on one platform.
- **Our plan (record + replay as a device model).** Record a real GPU run — kernel launch
  sequence with grid/block configs and arguments, kernel durations, stream events, memory
  copies, collective membership — as a device trace, and replay it on CPU as a device
  model inside the deterministic guest: the guest sees a virtio-like "GPU" device whose
  completions are scheduled on the virtual clock from the recorded durations, and whose
  outputs are the recorded buffers. The CPU replay can be a CPU implementation of the
  kernels (the kernels are small in the workloads we care about: this is our GPU failure
  replay / gpu-lab line) or a cached output table keyed by launch tuple. Snapshot/fork
  then works because the device state is just guest memory + the recorded trace. A real
  GPU can still be attached for performance, but it is then a *record* source, not part
  of the deterministic run.

## 5. What is testable on egress-a (no GPU, no smartNIC, no SR-IOV)

Testable today, virtual only:
- **virtio-blk / virtio-net determinism** — done, `docs/microvm-route.md` §7 (diskwork
  5/5, network 4/4, A4 pins 10/10 with both attached).
- **vhost-net / TAP + coordinator link model** — the lockstep arm (§11) already models the
  network deterministically at the coordinator; a vhost-user-net backend can be added
  without hardware.
- **vhost-user-blk / vhost-user-fs** — CH generic vhost-user device + snapshot/restore is
  supported on KVM without special hardware; a good next test for "device state in the
  snapshot" (needs a vhost-user backend binary, e.g. the CH reference backends).
- **software RDMA over a virtual NIC** (`rdma_rxe`/`siw` in the guest) — exercises the
  RDMA API path (completions, CQ events) against a deterministic NIC; not hardware RDMA.
- **A deterministic emulated GPU device** as a guest-side virtio device model with a
  CPU replay backend — pure software, can be prototyped on egress-a.

Needs real hardware (cannot be tested here):
- VFIO passthrough of a GPU or smartNIC and its state snapshot (needs an IOMMU group to
  bind, a spare device, and for snapshot a driver implementing VFIO migration v2).
- SR-IOV VF creation (needs a PF with SR-IOV and host admin rights), vDPA (needs a
  ConnectX-6+ or similar vDPA-capable NIC).
- GPU run recording (needs a CUDA-capable GPU).

**First experiment to try next (pure software, egress-a):** a vhost-user-blk device on
CH, snapshot/restore across a fork, and check the restored branches read identical data
and produce identical traces — it directly tests the "device state in the snapshot" path
without any hardware. After that, the record/replay prototype for a virtio-net queue
(replaying recorded RX completions against the virtual clock) is the code that a real
smartNIC or GPU would plug into.

# speed — KVM + patched guest kernel vs ptrace (detsim SPEED lane)

Same FTLC-built workload (`target bench`, 6 syscalls/op: pwrite, pread, clock_gettime,
getrandom, sendto, recvfrom), 500k ops, egress-a.

| arm | vs host native (/dev/shm) |
|---|---|
| **full A4 stack** — KVM guest + patched 6.12.99 kernel (`vDSO→syscall`, seeded RNG, raw-tp clock, syscall-boundary `time()` hook, sleep-skip, sched_ext FIFO), `mitigations=off pti=off` | **0.62×** (1.06 s) — no slowdown |
| lightweight stack (mask 1: raw-tp clock + kernel RNG, `mitigations=off pti=off`) | **0.39×** (0.665 s) |
| same full stack, default mitigations | 2.10× |
| ptrace (`speedbench`) | **46.5–52.4×** |
| seccomp user-notif (`fasttrace`) | **23.4–26.9×** |

- `mitigations=off pti=off` is part of the recipe: without it the guest's per-syscall
  mitigation cost makes the full arm 2.10× native.
- The expensive hook was `fmod_ret ktime_get_real_seconds` (+0.70 µs/op, called by
  pwrite/pread for timestamps at 500k ops); **replaced** by an fmod_ret on
  `__x64_sys_time` at the syscall boundary (`kernel/a4/src/detsim_eff.c`, mask bit 4,
  verified 2/2 identical `TRACE n=96 hash=e85134530a09a6b8` on the A4 workload with
  the full stack under `mitigations=off pti=off`).
- Files: `RESULTS.md` (all arms + deltas), `LAYERS.md` (what we take over / forward to
  the real kernel / leave to hardware), `detsim_kp.c` (FTLC kprobe loader used for the
  kprobe arm), `init3`, `qrun.sh`, `qrun2.sh` (guest init + runners).
- Launch template with `mitigations=off pti=off`: `qemu/kvm-deterministic-guest.sh`.
- eBPFOS 7.1.8 kernel-component numbers (apache-fastpath **17.36–17.67× native**, p99
  6.61 → 0.141 ms; sleep-dominated syscall microbench 110–118×; the 10× reachable /
  not-reachable table) are in the README "Performance (measured)" section and
  [`docs/ebpfos-5level.md`](../docs/ebpfos-5level.md).

## Layer boundary in one line

Time / randomness / scheduling / interrupt timers / external IO completion order = **ours**
(in the guest kernel, at most the hypervisor at effect boundaries); all other syscalls,
filesystem, network stack, process lifecycle = **forwarded untouched to the real Linux
kernel**; memory ordering / atomics / cache coherence / speculation = **hardware**, never
rewritten, handled by single-vCPU serialisation. Full table: `LAYERS.md`.

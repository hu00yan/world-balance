#!/usr/bin/env bash
# Deterministic KVM guest template (detsim A4 + SPEED lanes).
#
# Guest kernel: patched Linux 6.12.99 (bzImage.rng) with the vDSO->syscall patch,
# kernel seeded RNG (A3), and the eBPF effect loader (detsim_eff) doing:
#   mask bit 1  raw-tracepoint clock_gettime rewrite
#   mask bit 4  fmod_ret on __x64_sys_time (syscall-boundary time() hook; replaces
#               the expensive fmod_ret on ktime_get_real_seconds)
#   mask bit 8  fmod_ret skip of clock_nanosleep / nanosleep (timer effect)
# plus sched_ext FIFO (detsched.bpf.o) on one vCPU.
#
# Measured (SPEED lane, egress-a, 500k ops x 6 syscalls/op, target bench):
#   full stack (mask 13 + scx + kernel RNG) with mitigations=off pti=off:
#       1.06 s = 0.62x host native (/dev/shm)   -- no slowdown at all
#   lightweight stack (mask 1 = raw-tp clock + kernel RNG): 0.665 s = 0.39x native
#   same full stack with default mitigations: 2.10x native  (misses the bar)
#   contrast: ptrace 46.5-52.4x native, seccomp user-notif 23.4-26.9x
#
# "mitigations=off pti=off" is part of the recipe, not optional tuning.
#
# Usage: ./kvm-deterministic-guest.sh [kernel] [initrd] [seed]
# The initrd is expected to run detsim_eff + the workload from /proc/cmdline
# (see kernel/a4/src/init, speed/init3).

set -euo pipefail
KERNEL="${1:-bzImage.rng}"
INITRD="${2:-initrd.cpio.gz}"
SEED="${3:-1}"
MEM="${MEM:-1024}"
QEMU="${QEMU:-qemu-system-x86_64}"

exec "$QEMU" \
  -m "$MEM" -smp 1 -enable-kvm -cpu host \
  -kernel "$KERNEL" -initrd "$INITRD" \
  -append "console=ttyS0 rdinit=/init panic=-1 quiet \
mitigations=off pti=off nokaslr random.trust_cpu=off clocksource=tsc nowatchdog \
ds.seed=$SEED ds.mask=13 ds.scx=1 detsim_rng.seed=$SEED ds.ops=${OPS:-500000}" \
  -nographic -no-reboot

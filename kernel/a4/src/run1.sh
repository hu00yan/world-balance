#!/bin/bash
# usage: run1.sh <kernel> <seed> <mask> <scx> [smp]
cd /home/boxd/detsimA4
K=${1:-linux/arch/x86/boot/bzImage}
SMP=${5:-1}
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 1024 -smp $SMP \
  -kernel "$K" -initrd initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 ds.seed=$2 ds.mask=$3 ds.scx=$4" -nographic -no-reboot \
  -enable-kvm -cpu host 2>&1 | tr -d "\r"

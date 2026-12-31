#!/bin/bash
# usage: run2.sh <kernel> <seed> <mask> <scx> [rng=1] [smp=1]
cd /home/boxd/detsimA4
K=${1:-bzImage.rng}
S=$2; M=$3; X=$4; R=${5:-1}; SMP=${6:-1}
RNG=""
if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 1024 -smp $SMP \
  -kernel "$K" -initrd initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 ds.seed=$S ds.mask=$M ds.scx=$X $RNG" \
  -nographic -no-reboot -enable-kvm -cpu host 2>&1 | tr -d "\r"

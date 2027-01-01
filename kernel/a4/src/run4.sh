#!/bin/bash
# usage: run4.sh <kernel> <seed> <mask> <scx> <rng> <wl> <fault|-> [smp=1]
cd /home/boxd/detsimA4
K=${1:-bzImage.rng2}
S=$2; M=$3; X=$4; R=${5:-1}; W=${6:-workload}; F=${7:--}; SMP=${8:-1}
RNG=""; if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
FL=""; if [ "$F" != "-" ]; then FL="ds.fault=$F"; fi
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 1024 -smp $SMP \
  -kernel "$K" -initrd initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 ds.seed=$S ds.mask=$M ds.scx=$X ds.wl=$W $RNG $FL" \
  -nographic -no-reboot -enable-kvm -cpu host 2>&1 | tr -d "\r"

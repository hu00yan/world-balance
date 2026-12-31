#!/bin/bash
D=/home/boxd/detsim-speed
K=$1; S=$2; M=$3; X=$4; R=$5; O=$6; EXTRA=$7
RNG=""
if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
QEMU_AUDIO_DRV=none timeout 300 qemu-system-x86_64 -m 1024 -smp 1 \
  -kernel "$K" -initrd $D/initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 quiet ds.seed=$S ds.mask=$M ds.scx=$X ds.ops=$O $RNG $EXTRA" \
  -nographic -no-reboot -enable-kvm -cpu host > $D/qemu.out 2>&1 || true
WL=$(grep -a 'GUEST_T0=' $D/qemu.out | tr -d '\r' | sed 's/.*GUEST_T0=//')
echo "guest_times=[$WL]"
grep -a -E 'RESULT' $D/qemu.out | tr -d '\r' | head -1

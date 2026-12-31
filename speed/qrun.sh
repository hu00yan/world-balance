#!/bin/bash
D=/home/boxd/detsim-speed
K=$1; S=$2; M=$3; X=$4; R=$5; O=$6
RNG=""
if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
t0=$(date +%s%N)
QEMU_AUDIO_DRV=none timeout 300 qemu-system-x86_64 -m 1024 -smp 1 \
  -kernel "$K" -initrd $D/initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 quiet ds.seed=$S ds.mask=$M ds.scx=$X ds.ops=$O $RNG" \
  -nographic -no-reboot -enable-kvm -cpu host > $D/qemu.out 2>&1 || true
t1=$(date +%s%N)
WL=$(grep -a 'GUEST_T0=' $D/qemu.out | tr -d '\r' | sed 's/.*GUEST_T0=//')
echo "wall_ms=$(( (t1 - t0) / 1000000 )) guest_times=[$WL]"
grep -a -E 'EFF_ATTACH|RESULT' $D/qemu.out | tr -d '\r' | head -2

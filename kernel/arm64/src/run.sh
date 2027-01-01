#!/bin/bash
# usage: run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload] [fault=-]
cd "$(dirname "$0")"
S=$1; M=$2; X=$3; R=${4:-1}; SMP=${5:-1}; MODE=${6:-0}; WL=${7:-workload}; F=${8:--}
RNG=""
if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
FL=""
if [ "$F" != "-" ]; then FL="ds.fault=$F"; fi
timeout 90 /opt/homebrew/bin/qemu-system-aarch64 -M virt -cpu host -smp $SMP -m 1024 \
  -kernel Image -initrd initrd.cpio.gz \
  -append "console=ttyAMA0 rdinit=/init panic=-1 nokaslr random.trust_cpu=off ds.seed=$S ds.mask=$M ds.scx=$X ds.mode=$MODE ds.wl=$WL $RNG $FL" \
  -nographic -no-reboot -accel hvf 2>&1 | tr -d '\r'

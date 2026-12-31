#!/bin/bash
# vDSO-patch ablation kernel (Image.novdso): usage as run.sh
# usage: run_novdso.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
cd "$(dirname "$0")"
S=$1; M=$2; X=$3; R=${4:-1}; SMP=${5:-1}; MODE=${6:-0}; WL=${7:-workload}
RNG=""
if [ "$R" = "1" ]; then RNG="detsim_rng.seed=$S"; fi
timeout 30 /opt/homebrew/bin/qemu-system-aarch64 -M virt -cpu host -smp $SMP -m 1024 \
  -kernel Image.novdso -initrd initrd.cpio.gz \
  -append "console=ttyAMA0 rdinit=/init panic=-1 nokaslr random.trust_cpu=off ds.seed=$S ds.mask=$M ds.scx=$X ds.mode=$MODE ds.wl=$WL $RNG" \
  -nographic -no-reboot -accel hvf 2>&1 | tr -d '\r'

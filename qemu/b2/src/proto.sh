#!/bin/bash
# B2 prototype: JIT-speed TCG + deterministic virtual time (QEMU 8.2.2, 1 vCPU).
# Run inside ~/b2 on egress-b after: ./ftlc -O2 -mno-avx -mno-avx2 -o bench bench.c && bash mkinitrd.sh
set -u
cd ~/b2
Q="qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 -display none -no-reboot -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 -kernel vmlinuz-virt -initrd initrd.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none -serial stdio"
A="console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- 1000000"
mode="$1"
if [ "$mode" = "det" ]; then
  for i in 1 2 3 4 5; do timeout 60 python3 runmeas.py $Q -append "$A" -icount shift=0,sleep=off,align=off 2>&1 | grep -E 'WALL_BENCH|TSC |MONO |REAL |BENCH_END'; done
elif [ "$mode" = "raw" ]; then
  for i in 1 2 3; do timeout 60 python3 runmeas.py $Q -append "$A" 2>&1 | grep -E 'WALL_BENCH|TSC |MONO |REAL |BENCH_END'; done
elif [ "$mode" = "speed" ]; then
  for cfg in "" "-icount shift=0,sleep=off,align=off"; do
    timeout 300 python3 runmeas.py $Q -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- 50000000" $cfg 2>&1 | grep -E 'WALL_BENCH|TSC |MONO |REAL |BENCH_END'
  done
fi

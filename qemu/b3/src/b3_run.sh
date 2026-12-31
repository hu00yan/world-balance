#!/bin/bash
# usage: [APPEND_EXTRA="..."] [RTC="base=..."] b3_run.sh <mode> <logfile> [extra qemu args...]
set -u
cd ~/detsim-b3
MODE=$1; LOG=$2; shift 2
timeout 600 qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp 1 -m 512 \
  -display none -no-reboot -nodefaults -monitor none -rtc ${RTC:-base=2000-01-01T00:00:00} \
  -kernel vmlinuz-virt -initrd initrd.cpio.gz -cpu qemu64,-rdrand,-rdseed \
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=$MODE ${APPEND_EXTRA:-}" \
  -serial file:$LOG "$@"
echo "qemu_exit=$?"

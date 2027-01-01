#!/bin/bash
set -u
cd ~/detsim-d
QEMU=$HOME/detsim-d/qemu/build/qemu-system-x86_64
APPEND="console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog"
run() { # outlog extra...
  local log=$1; shift
  timeout 180 $QEMU -machine pc -accel tcg,thread=single -smp 2 -m 512 -display none \
    -no-reboot -nodefaults -monitor none -rtc base=2000-01-01T00:00:00 \
    -kernel vmlinuz-virt -initrd initramfs.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none \
    -append "$APPEND" "$@" -serial file:"$log"
}

echo "=== baseline (patched QEMU, no replay)"
rm -f base.log
run base.log -icount shift=8,sleep=off,align=off >/dev/null 2>&1
grep -m1 '^H=' base.log; grep -m1 '^first_switches=' base.log

echo "=== record (rr=record, smp=2)"
rm -f smp.rr rec.log
run rec.log -icount shift=8,sleep=off,align=off,rr=record,rrfile=smp.rr > rec.stdout 2>&1
echo "record rc=$? rr_size=$(stat -c %s smp.rr 2>/dev/null)"
grep -m1 '^H=' rec.log; grep -m1 '^first_switches=' rec.log
head -3 rec.stdout

echo "=== replay x3"
for i in 1 2 3; do
  rm -f rep$i.log
  run rep$i.log -icount shift=8,sleep=off,align=off,rr=replay,rrfile=smp.rr > rep$i.stdout 2>&1
  echo "replay$i rc=$? $(grep -m1 '^H=' rep$i.log) $(grep -m1 '^first_switches=' rep$i.log)"
  head -2 rep$i.stdout
done

#!/bin/bash
set -e
cd /home/boxd/detsimE2
rm -rf initrd && mkdir -p initrd/bin initrd/proc initrd/sys initrd/dev initrd/tmp
cp /home/boxd/detsimA/bb/usr/bin/busybox initrd/bin/busybox
ln -sf busybox initrd/bin/sh
cp init_e2 initrd/init
cp scxraw initrd/scxraw
cp /home/boxd/detsimA/cpubench initrd/cpubench
chmod +x initrd/init initrd/scxraw initrd/cpubench
(cd initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
ls -la initrd.cpio.gz
QEMU_AUDIO_DRV=none timeout 45 qemu-system-x86_64 -m 2048 -smp 1 \
  -kernel /home/boxd/detsimA/linux-6.12.99/arch/x86/boot/bzImage \
  -initrd initrd.cpio.gz -append "console=ttyS0 rdinit=/init panic=-1" \
  -nographic -no-reboot -enable-kvm -cpu host > "${1:-boot-e2.log}" 2>&1 || true
echo "=== markers ==="
grep -a -n -E "=== boot ok|btf:|scxraw|btf:|maps:|progs:|struct_ops|SCX detsim|sched_ext|cmd exited|enqueue count|enqueued pids|Kernel panic|Oops|BUG:|=== done" "${1:-boot-e2.log}" | head -40
wc -l "${1:-boot-e2.log}"

#!/bin/bash
set -e
cd /home/boxd/ebpf-spike/raw2
rm -rf root && mkdir -p root/bin root/proc root/sys root/dev root/tmp
cp /usr/bin/busybox root/bin/busybox
ln -sf busybox root/bin/sh
cp init root/init; chmod +x root/init
~/ftlc -O2 -o root/tests raw2.c
chmod +x root/tests
(cd root && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 1024 -smp 1 -kernel ../kimg-vmlinuz -initrd initrd.cpio.gz -append "console=ttyS0 rdinit=/init panic=-1" -nographic -no-reboot -enable-kvm -cpu host > boot.log 2>&1 || true
sed -n '/=== boot ok ===/,$p' boot.log | head -40

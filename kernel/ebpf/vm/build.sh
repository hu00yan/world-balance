#!/bin/bash
set -e
cd /home/boxd/ebpf-spike/vm
rm -rf root && mkdir -p root/bin root/proc root/sys root/dev root/tmp root/sys/fs/bpf
cp /usr/bin/busybox root/bin/busybox
ln -sf busybox root/bin/sh
cp init root/init; chmod +x root/init
for p in cgt cgt0 kget kmono gr gtod tsec; do
  clang -O2 -g -target bpf -D__TARGET_ARCH_x86 -I/usr/include/x86_64-linux-gnu -c $p.bpf.c -o root/$p.bpf.o
done
gcc -O2 -static -o root/tests loader.c -lbpf -lelf -lz -lzstd
chmod +x root/tests
(cd root && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
ls -la initrd.cpio.gz
mkdir -p kimg/boot && cp -f ../kimg-vmlinuz kimg/boot/vmlinuz
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 1024 -smp 1 -kernel kimg/boot/vmlinuz -initrd initrd.cpio.gz -append "console=ttyS0 rdinit=/init panic=-1" -nographic -no-reboot -enable-kvm -cpu host > boot.log 2>&1 || true
sed -n '/=== boot ok ===/,$p' boot.log | head -80

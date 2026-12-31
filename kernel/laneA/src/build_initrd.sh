#!/bin/bash
set -e
cd /home/boxd/detsimA
rm -rf initrd && mkdir -p initrd/bin initrd/proc initrd/sys initrd/dev initrd/tmp
cp bb/usr/bin/busybox initrd/bin/busybox
ln -sf busybox initrd/bin/sh
cp init initrd/init
for f in t_clock t_rand bpfdet bpfmodret scxload fifo.bpf.o cpubench; do [ -f $f ] && cp $f initrd/$f; done
mkdir -p initrd/lib/x86_64-linux-gnu initrd/lib64
for l in libbpf.so.1 libc.so.6 libelf.so.1 libz.so.1 libzstd.so.1; do cp /lib/x86_64-linux-gnu/$l initrd/lib/x86_64-linux-gnu/ 2>/dev/null; done
cp /lib64/ld-linux-x86-64.so.2 initrd/lib64/ 2>/dev/null
chmod +x initrd/init
(cd initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
ls -la initrd.cpio.gz
QEMU_AUDIO_DRV=none timeout 45 qemu-system-x86_64 -m 2048 -smp 1 -kernel ${KERNEL:-linux-6.12.99/arch/x86/boot/bzImage} -initrd initrd.cpio.gz -append "console=ttyS0 rdinit=/init panic=-1" -nographic -no-reboot -enable-kvm -cpu host > boot.log 2>&1 || true
echo "=== markers ==="
grep -a -n -E "=== boot ok|btf:|unpriv|kprobe_events:|sched_ext|--- t_|=== done|Kernel panic|Oops|BUG:" boot.log | head -20
wc -l boot.log

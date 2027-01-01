#!/bin/bash
# Build + boot the detsim A2 deterministic sched_ext experiment on egress-a.
# Usage: SMP=4 OUT=a2/boot.log bash build.sh
set -e
cd /home/boxd/detsimA
K=$PWD/linux-6.12.99
A2=$PWD/a2
SMP=${SMP:-4}
OUT=${OUT:-$A2/boot.log}

# 1. BPF scheduler (clang-18 allowed for BPF objects only)
clang-18 -g -O2 -target bpf -D__TARGET_ARCH_x86 \
  -I$K/tools/sched_ext/include -I$K/tools/lib/bpf -I$K/tools/include \
  -c $A2/src/detsched.bpf.c -o $A2/detsched.bpf.o
llvm-strip -g $A2/detsched.bpf.o

# 2. workload (FTLC)
~/ftlc -O2 -pthread -o $A2/workload $A2/src/workload.c

# 3. initramfs (busybox + libbpf so we can load struct_ops without a C compiler on the guest)
rm -rf $A2/initrd && mkdir -p $A2/initrd/bin $A2/initrd/proc $A2/initrd/sys $A2/initrd/dev
cp bb/usr/bin/busybox $A2/initrd/bin/busybox
ln -sf busybox $A2/initrd/bin/sh
cp $A2/src/init $A2/initrd/init
cp $A2/workload $A2/detsched.bpf.o $A2/initrd/
cp $A2/src/scxrun.py $A2/initrd/scxrun.py
# python
mkdir -p $A2/initrd/usr/bin $A2/initrd/usr/lib
cp /usr/bin/python3.12 $A2/initrd/usr/bin/python3
ln -sf python3 $A2/initrd/usr/bin/python3.12
cp -a /usr/lib/python3.12 $A2/initrd/usr/lib/
mkdir -p $A2/initrd/lib/x86_64-linux-gnu $A2/initrd/lib64
for l in libc.so.6 libm.so.6 libz.so.1 libexpat.so.1 libbpf.so.1 libelf.so.1 libzstd.so.1 libffi.so.8; do
  cp /lib/x86_64-linux-gnu/$l $A2/initrd/lib/x86_64-linux-gnu/ 2>/dev/null || echo "missing $l"
done
cp /lib64/ld-linux-x86-64.so.2 $A2/initrd/lib64/
chmod +x $A2/initrd/init
(cd $A2/initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > $A2/initrd.cpio.gz

# 4. boot
QEMU_AUDIO_DRV=none timeout 60 qemu-system-x86_64 -m 2048 -smp $SMP \
  -kernel $K/arch/x86/boot/bzImage -initrd $A2/initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1" -nographic -no-reboot \
  -enable-kvm -cpu host > $OUT 2>&1 || true
echo "=== summary from $OUT ==="
grep -a -E "^(---|TRACE|ATTACH|DETACH|nproc)" $OUT | tr -d '\r'

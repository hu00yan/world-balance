#!/bin/bash
# Build the arm64 detsim initramfs. Run inside OrbStack (Linux aarch64) with
# ~/arm/ws holding the compiled binaries. The single initrd carries both the A4
# workload (/workload) and the general concurrent workload (/workload_mt);
# the kernel cmdline picks the scheduler mode.
set -e
cd ~/arm/ws
rm -rf initrd && mkdir -p initrd/bin initrd/lib initrd/proc initrd/sys initrd/dev initrd/tmp
cp /usr/bin/busybox initrd/bin/busybox
ln -sf busybox initrd/bin/sh
cp init initrd/init && chmod +x initrd/init
cp detsim_eff workload workload_mt workload_ttl workload_faults scxrun detsched.bpf.o t_clock t_gtod t_time initrd/
cp faults/*.seed initrd/
cp /lib/ld-linux-aarch64.so.1 initrd/lib/
for l in libc.so.6 libm.so.6 libz.so.1 libbpf.so.1 libelf.so.1 libzstd.so.1; do
  cp /lib/aarch64-linux-gnu/$l initrd/lib/
done
(cd initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
echo "wrote $(pwd)/initrd.cpio.gz"

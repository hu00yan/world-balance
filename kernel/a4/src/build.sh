#!/bin/bash
set -e
cd /home/boxd/detsimA4
~/ftlc -O2 -o detsim_eff src/detsim_eff.c
~/ftlc -O2 -pthread -o workload src/workload.c
~/ftlc -O2 -pthread -o workload_ttl src/workload_ttl.c
~/ftlc -O2 -pthread -o workload_faults src/workload_faults.c
rm -rf initrd && mkdir -p initrd/bin initrd/proc initrd/sys initrd/dev initrd/tmp
cp ~/detsimA/bb/usr/bin/busybox initrd/bin/busybox
ln -sf busybox initrd/bin/sh
cp src/init initrd/init
cp detsim_eff workload workload_ttl workload_faults initrd/
cp src/faults/*.seed initrd/ 2>/dev/null || true
cp ~/detsimA/a2/detsched.bpf.o ~/detsimA/a2/src/scxrun.py initrd/
mkdir -p initrd/usr/bin initrd/usr/lib
cp /usr/bin/python3.12 initrd/usr/bin/python3
ln -sf python3 initrd/usr/bin/python3.12
cp -a /usr/lib/python3.12 initrd/usr/lib/
mkdir -p initrd/lib/x86_64-linux-gnu initrd/lib64
for l in libc.so.6 libm.so.6 libz.so.1 libexpat.so.1 libbpf.so.1 libelf.so.1 libzstd.so.1 libffi.so.8; do
  cp /lib/x86_64-linux-gnu/$l initrd/lib/x86_64-linux-gnu/ 2>/dev/null || echo "missing $l"
done
cp /lib64/ld-linux-x86-64.so.2 initrd/lib64/
chmod +x initrd/init
(cd initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
ls -la initrd.cpio.gz

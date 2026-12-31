#!/bin/bash
set -e
cd /home/boxd/detsimA3
rm -rf initrd && mkdir -p initrd/bin initrd/proc initrd/sys initrd/dev initrd/tmp
cp /home/boxd/detsimA/bb/usr/bin/busybox initrd/bin/busybox
ln -sf busybox initrd/bin/sh
cp init initrd/init
[ -f t_detrng ] && cp t_detrng initrd/t_detrng
[ -f mod/detrng_bech.ko ] && cp mod/detrng_bech.ko initrd/detrng_bech.ko
chmod +x initrd/init
(cd initrd && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
OUT=${1:-boot.log}
EXTRA=${EXTRA:-}
KERNEL=${KERNEL:-/home/boxd/detsimA/linux-6.12.99/arch/x86/boot/bzImage}
QEMU_AUDIO_DRV=none timeout ${TMO:-90} qemu-system-x86_64 -m 2048 -smp 1 \
  -kernel "$KERNEL" -initrd initrd.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 $EXTRA" \
  -nographic -no-reboot -enable-kvm -cpu host > "$OUT" 2>&1 || true
echo "=== markers ($OUT) ==="
grep -a -n -E "=== boot ok|--- |^getrandom\(|^urandom_read|^parent|^child|^scoped|^unscoped|^proc-state|^bench-first|detrng_bech|detsim_rng:|=== done|Kernel panic|Oops|BUG:" "$OUT" | tail -40

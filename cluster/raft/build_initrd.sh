#!/bin/bash
# Build the Raft guest initramfs: raftkv /init + the three virtio-net modules
# extracted from Alpine's initramfs-virt (kernel 6.6.134-0-virt).
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
C=$ROOT/cluster
INITRAMFS=${1:-$C/.cache/initramfs-virt}
OUT=${2:-$C/out/raft_initrd.cpio.gz}
mkdir -p "$(dirname "$INITRAMFS")" "$(dirname "$OUT")"
if [ ! -s "$INITRAMFS" ]; then
  for _ in 1 2 3 4 5; do
    curl -fsSL --retry 5 --retry-delay 2 -o "$INITRAMFS" \
      https://dl-cdn.alpinelinux.org/alpine/v3.20/releases/x86_64/netboot/initramfs-virt && break
    sleep 2
  done
fi
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
(cd "$TMP" && gzip -dc "$INITRAMFS" | cpio -id --quiet 'lib/modules/*' 2>/dev/null)
mkdir -p "$TMP/rootfs/lib/modules/6.6.134-0-virt"
cp "$C/bin/raftkv" "$TMP/rootfs/init"
for f in $(find "$TMP/lib/modules" -name 'failover.ko' -o -name 'net_failover.ko' -o -name 'virtio_net.ko'); do
  cp "$f" "$TMP/rootfs/lib/modules/6.6.134-0-virt/"
done
(cd "$TMP/rootfs" && find . -print | cpio -o -H newc 2>/dev/null | gzip -1) > "$OUT"
echo "built $OUT" >&2

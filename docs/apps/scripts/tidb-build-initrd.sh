#!/bin/bash
# build per-role initrds: pd, tikv, tidb, client
set -eu
cd /home/boxd/wbapps-p1/tidb-lockstep
C=/home/boxd/wbapps-p1/tiup/components
TMP=$(mktemp -d)
(cd "$TMP" && gzip -dc /home/boxd/wbapps-p1/tidb-lockstep/cache/initramfs-virt | cpio -id --quiet 'lib/modules/*' 2>/dev/null)
for role in pd tikv tidb client; do
  R=rootfs-$role
  rm -rf "$R" && mkdir -p "$R/lib64" "$R/lib/x86_64-linux-gnu" "$R/lib/modules/6.6.134-0-virt" "$R/data" "$R/tmp" "$R/proc" "$R/sys" "$R/dev" "$R/etc"
  cp guestinit "$R/init"
  case $role in
    pd) cp $C/pd/v8.5.8/pd-server "$R/" ;;
    tikv) cp $C/tikv/v8.5.8/tikv-server "$R/" ;;
    tidb) cp $C/tidb/v8.5.8/tidb-server "$R/" ;;
    client) cp /home/boxd/wbapps-p1/tidb/wbsql "$R/" ;;
  esac
  cp /lib64/ld-linux-x86-64.so.2 "$R/lib64/"
  for l in libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1 libresolv.so.2 libgcc_s.so.1 libz.so.1; do cp /lib/x86_64-linux-gnu/$l "$R/lib/x86_64-linux-gnu/" 2>/dev/null || true; done
  for f in $(find "$TMP/lib/modules" -name 'failover.ko' -o -name 'net_failover.ko' -o -name 'virtio_net.ko'); do cp "$f" "$R/lib/modules/6.6.134-0-virt/"; done
  (cd "$R" && find . -print0 | cpio --null -o -H newc 2>/dev/null | gzip -1) > initrd-$role.cpio.gz
  ls -la initrd-$role.cpio.gz
  rm -rf "$R"
done
rm -rf "$TMP"

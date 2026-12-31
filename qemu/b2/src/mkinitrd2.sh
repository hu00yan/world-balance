#!/bin/bash
set -e
cd ~/b2
rm -rf irdir2 && mkdir -p irdir2
cp bench_shapes irdir2/init
chmod +x irdir2/init
(cd irdir2 && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd_shapes.cpio.gz
ls -la initrd_shapes.cpio.gz

#!/bin/bash
set -e
cd ~/b2
rm -rf irdir3 && mkdir -p irdir3
cp bench_misc irdir3/init
chmod +x irdir3/init
(cd irdir3 && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd_misc.cpio.gz
ls -la initrd_misc.cpio.gz

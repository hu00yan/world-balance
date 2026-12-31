#!/bin/bash
set -e
cd ~/b2
rm -rf irdir4 && mkdir -p irdir4
cp bench_rep irdir4/init
chmod +x irdir4/init
(cd irdir4 && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd_rep.cpio.gz
ls -la initrd_rep.cpio.gz

#!/bin/bash
set -e
cd ~/b2
rm -rf irdir && mkdir -p irdir
cp bench irdir/init
chmod +x irdir/init
(cd irdir && find . | cpio -o -H newc 2>/dev/null | gzip -1) > initrd.cpio.gz
ls -la initrd.cpio.gz

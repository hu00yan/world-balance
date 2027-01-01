#!/bin/bash
# Build the treeguest initramfs for detsim-tree (static C++ /init + Alpine virt kernel).
# Produces ./initramfs.cpio.gz and ./vmlinuz-virt in this directory, which is where
# detsim-tree looks for them by default.
set -eu
cd "$(dirname "$0")"
KERNEL_URL=https://dl-cdn.alpinelinux.org/alpine/v3.20/releases/x86_64/netboot/vmlinuz-virt

[ -f vmlinuz-virt ] || curl -fsSL -o vmlinuz-virt "$KERNEL_URL"

rm -rf irdir
mkdir -p irdir
"${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}" -std=gnu++23 -O2 -march=x86-64 -mno-avx -o irdir/init treeguest.cpp
(cd irdir && find . | cpio -o -H newc | gzip) > initramfs.cpio.gz
ls -l initramfs.cpio.gz vmlinuz-virt

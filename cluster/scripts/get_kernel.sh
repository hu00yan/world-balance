#!/bin/bash
# Fetch the Alpine virt kernel used by the QEMU cluster arm if it is missing.
set -eu
K=${1:-"$(cd "$(dirname "$0")/.." && pwd)/.cache/vmlinuz-virt"}
mkdir -p "$(dirname "$K")"
if [ -s "$K" ]; then
  exit 0
fi
URL=${WB_KERNEL_URL:-https://dl-cdn.alpinelinux.org/alpine/v3.20/releases/x86_64/netboot/vmlinuz-virt}
echo "downloading kernel: $URL -> $K" >&2
curl -fsSL --retry 5 --retry-delay 2 -o "$K" "$URL"
ls -l "$K" >&2

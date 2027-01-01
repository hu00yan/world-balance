#!/bin/sh
# Build an eBPFOS 7.1.8 kernel with ptview-5level.patch, configured for 5-level paging.
# Requirements on the host: clang-18, lld-18 (LLVM=-18), make, flex, bison, bc,
# libelf-dev (gelf.h), dwarves (pahole) and git; ~8 GB free disk, 8 cores recommended.
# Prints the path of the ready bzImage on stdout's last line.
set -eu
ROOT=$(cd "$(dirname "$0")" && pwd)
EBPFOS_HOME=${EBPFOS_HOME:-$HOME/ebpfos-kit}
REPO="$EBPFOS_HOME/ebpfos"
KSRC=${KSRC:-$EBPFOS_HOME/ebpfos-linux}
KBUILD=${KBUILD:-$EBPFOS_HOME/kbuild-fix}
KERNEL_PIN=342807e6f3d6eef4f764cfdc6f83338055b43ab1

if [ ! -f /usr/include/gelf.h ]; then
  echo "missing /usr/include/gelf.h (libelf-dev): sudo apt-get install -y libelf-dev dwarves" >&2
  exit 1
fi
if ! command -v pahole >/dev/null 2>&1; then
  echo "missing pahole (dwarves): sudo apt-get install -y libelf-dev dwarves" >&2
  exit 1
fi

if [ ! -d "$KSRC/.git" ]; then
  git init -q "$KSRC"
  git -C "$KSRC" remote add origin https://github.com/eunomia-bpf/ebpfos-linux.git
  git -C "$KSRC" fetch --depth 1 origin "$KERNEL_PIN" ||
    git -C "$KSRC" fetch --depth 1 origin ebpfos/v7.1.8
  git -C "$KSRC" checkout -q FETCH_HEAD
fi
if ! grep -q 'p4d = (p4d_t \*)copy' "$KSRC/kernel/ebpfos/ptview.c"; then
  git -C "$KSRC" apply "$ROOT/ptview-5level.patch"
fi

printf 'CONFIG_X86_5LEVEL=y\n' > "$EBPFOS_HOME/5level.config"
# rung 04-isolation config: merge the eBPFOS config fragments with the 5-level fragment.
mkdir -p "$KBUILD"
if [ -x "$KSRC/scripts/kconfig/merge_config.sh" ]; then
  FRAGS=""
  [ -d "$REPO/configs" ] && FRAGS=$(find "$REPO/configs" -name '*04-isolation*' -o -name 'base.config' 2>/dev/null | tr '\n' ' ')
  "$KSRC/scripts/kconfig/merge_config.sh" -m -O "$KBUILD" $FRAGS "$EBPFOS_HOME/5level.config" >/dev/null
  make -C "$KSRC" O="$KBUILD" olddefconfig >/dev/null
else
  echo "kernel source has no scripts/kconfig/merge_config.sh" >&2
  exit 1
fi
grep -q '^CONFIG_PGTABLE_LEVELS=5$' "$KBUILD/.config"
grep -q '^CONFIG_DEBUG_INFO_BTF=y$' "$KBUILD/.config" ||
  { echo "built config lacks CONFIG_DEBUG_INFO_BTF; install dwarves/pahole and rerun" >&2; exit 1; }

make -C "$KSRC" O="$KBUILD" LLVM=-18 -j"$(nproc)" bzImage
ls -l "$KBUILD/arch/x86/boot/bzImage" >&2
echo "$KBUILD/arch/x86/boot/bzImage"

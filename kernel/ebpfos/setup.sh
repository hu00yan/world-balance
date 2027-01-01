#!/bin/sh
# Fetch the pinned eBPFOS CLI and the v0.1.0 release bundle used by this kit.
# Requirements: git, python3 (>=3.12) with venv, network access to GitHub.
# Installs nothing outside $EBPFOS_HOME (default ~/ebpfos-kit).
set -eu
ROOT=$(cd "$(dirname "$0")" && pwd)
EBPFOS_HOME=${EBPFOS_HOME:-$HOME/ebpfos-kit}
REPO="$EBPFOS_HOME/ebpfos"
BUNDLE="$EBPFOS_HOME/bundle"
CLI_PIN=7059abd40a0e2c4270474a21d7b8382fd4212272
mkdir -p "$EBPFOS_HOME"

if [ ! -d "$REPO/.git" ]; then
  git clone --depth 1 --filter=blob:none --sparse \
    https://github.com/eunomia-bpf/ebpfos.git "$REPO"
  git -C "$REPO" sparse-checkout set configs docs examples runtime tools
fi
if [ "$(git -C "$REPO" rev-parse HEAD 2>/dev/null || true)" != "$CLI_PIN" ]; then
  git -C "$REPO" fetch --depth 1 origin "$CLI_PIN"
  git -C "$REPO" checkout -q FETCH_HEAD
fi
if [ ! -x "$REPO/.venv/bin/ebpfos" ]; then
  python3 -m venv "$REPO/.venv"
  "$REPO/.venv/bin/pip" install -q -e "$REPO"
fi
if [ ! -f "$BUNDLE/manifest.json" ]; then
  "$REPO/.venv/bin/ebpfos" --bundle "$BUNDLE" fetch
fi
(cd "$BUNDLE" && sha256sum -c "$ROOT/expected/bundle.sha256")
echo "EBPFOS_HOME=$EBPFOS_HOME"

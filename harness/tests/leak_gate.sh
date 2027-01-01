#!/bin/bash
# leak_gate.sh — minimal observation-leak regression probes (same seed twice -> MATCH).
# Each probe exercises one leak class surfaced by real-application pilots.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT" || exit 1
WB="${WB:-$ROOT/wb}"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}"
SRC="$ROOT/harness/tests/leak_gate"
TMP="$(mktemp -d /tmp/detsim-leak-gate.XXXXXX)"
trap 'rm -rf "$TMP"' EXIT
pass=0; fail=0
[ -x "$WB" ] || { echo "missing $WB; run make all first"; exit 1; }

echo "== leak gate ($(uname -srm), $(date -u +%FT%TZ))"
for src in "$SRC"/*.c; do
  name=$(basename "$src" .c)
  if ! "$FTLC" -O2 -pthread -o "$TMP/$name" "$src" >"$TMP/$name.cc.log" 2>&1; then
    echo "FAIL compile $name"; tail -20 "$TMP/$name.cc.log"; fail=$((fail+1))
  fi
done

run_probe() {
  name="$1"; shift
  log="$TMP/$name.log"
  if "$WB" run --seed 7 --repeat 2 --trace-dir "$TMP/tr-$name" "$@" -- "$TMP/$name" >"$log" 2>&1 \
     && grep -q 'RESULT: MATCH' "$log"; then
    h=$(grep -E '^diff  rep1' "$log" | sed -E 's/.*hash=([0-9a-f]+).*/\1/' | head -1)
    printf 'PASS %-18s hash=%s\n' "$name" "${h:-?}"
    pass=$((pass+1))
  else
    printf 'FAIL %-18s\n' "$name"
    tail -8 "$log" | sed 's/^/  /'
    fail=$((fail+1))
  fi
}

for name in pid_probe proc_probe random_probe time_probe sockaddr_probe shm_probe ptr_probe unused_args_probe; do
  [ -x "$TMP/$name" ] || continue
  run_probe "$name"
done
if [ -x "$TMP/cwd_probe" ]; then
  run_probe cwd_probe --fresh-cwd
fi
if [ -x "$TMP/threads_probe" ]; then
  run_probe threads_probe --sched
fi

echo "== leak gate summary: $pass passed, $fail failed"
[ "$fail" -eq 0 ]

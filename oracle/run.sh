#!/usr/bin/env bash
# Reproduce the F3 invariant-oracle matrix: builds the clean workload + 5 kvd2
# mutants with FTLC (C++23) and runs each under the ptrace tracer with fault injection.
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
FTLC="${FTLC:-$(command -v ftlc || echo "$HOME/ftlc")}"
TS="${WB_TRACESAMPLE:-$ROOT/harness/bin/tracesample}"
BIN="$HERE/bin"
mkdir -p "$BIN"
cd "$HERE"

[ -x "$TS" ] || { echo "missing $TS — run 'make -C $ROOT all' first" >&2; exit 2; }

"$FTLC" -std=gnu++23 -O2 -o "$BIN/logq" workload/logq.cpp src/inv.cpp
for m in 0 1 2 3 4; do
  "$FTLC" -std=gnu++23 -O2 -DKVD_MUT=$m -o "$BIN/kvd2i_m$m" workload/kvd2i.cpp src/inv.cpp
done

echo "=== single-run mutant matrix"
for m in 0 1 2 3 4; do
  echo "=== m$m (no fault)"
  "$TS" --trace /tmp/t_m$m.tr --seed 1 -- "$BIN/kvd2i_m$m" seeds/ops.seed | grep -E 'INVARIANT|INVSTAT' || true
  echo "=== m$m (EIO at seq 10)"
  "$TS" --trace /tmp/t_m${m}_f.tr --seed 1 --disk-errno EIO@10,15 -- "$BIN/kvd2i_m$m" seeds/ops.seed | grep -E 'INVARIANT|INVSTAT' || true
done
echo "=== logq (clean workload)"
"$TS" --trace /tmp/t_logq.tr --seed 1 -- "$BIN/logq" seeds/lq.seed | grep -E 'INVARIANT|INVSTAT' || true

echo "=== random fault-plan scans (150 mutant / 100 clean)"
for m in 0 1 2 3 4; do
  "$ROOT/wb" scan --bin "$BIN/kvd2i_m$m" --ops seeds/ops.seed --n 150 --rng 7 --out "results/scan_m$m.json" > /dev/null
done
"$ROOT/wb" scan --bin "$BIN/logq" --ops seeds/lq.seed --n 100 --rng 13 --out results/scan_logq.json > /dev/null
echo "done"

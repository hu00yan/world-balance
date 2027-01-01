#!/bin/bash
# usage: run_lockstep.sh <seed> <nodes> <end_ms> <outdir>
set -euo pipefail
cd "$(dirname "$0")/.."
SEED=${1:-7}; NODES=${2:-2}; ENDMS=${3:-100}; OUT=${4:-out/lockstep}
rm -rf "$OUT"; mkdir -p "$OUT"
SOCK="$OUT/coord.sock"
./bin/multid coord --nodes "$NODES" --seed "$SEED" --end-ms "$ENDMS" --sock "$SOCK" --out "$OUT" > "$OUT/coord.log" 2>&1 &
CP=$!
for _ in $(seq 1 200); do [ -S "$SOCK" ] && break; sleep 0.02; done
PIDS=()
for i in $(seq 0 $((NODES-1))); do
  ./bin/multid node --id "$i" --nodes "$NODES" --seed "$SEED" --end-ms "$ENDMS" --sock "$SOCK" --out "$OUT" > "$OUT/node$i.log" 2>&1 &
  PIDS+=("$!")
done
for p in "${PIDS[@]}"; do wait "$p"; done
wait "$CP"
cat "$OUT/coord.log"
for i in $(seq 0 $((NODES-1))); do cat "$OUT/node$i.log"; done

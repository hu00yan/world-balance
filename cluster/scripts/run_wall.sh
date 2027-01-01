#!/bin/bash
# Control arm: wall clock + real UDP, two runs with the same seed.
set -euo pipefail
cd "$(dirname "$0")/.."
SEED=${1:-7}
OUT=${2:-out/wall}
PORT=${3:-17077}
rm -rf "$OUT"; mkdir -p "$OUT"
for r in 1 2; do
  ( ./bin/wallmulti -mode server -port "$PORT" -seed "$SEED" -n 100 > "$OUT/server_$r.log" ) &
  SP=$!
  sleep 0.15
  ( ./bin/wallmulti -mode client -port "$PORT" -seed "$SEED" -n 100 > "$OUT/client_$r.log" ) &
  CP=$!
  wait "$CP"; wait "$SP"
  cp wall-client.trace "$OUT/client_$r.trace"; cp wall-server.trace "$OUT/server_$r.trace"
done
cat "$OUT/client_1.log" "$OUT/client_2.log" "$OUT/server_1.log" "$OUT/server_2.log"

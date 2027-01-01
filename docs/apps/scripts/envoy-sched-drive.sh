#!/bin/bash
# One `wb run --sched --repeat 1` arm for Envoy on the ptrace lane.
# usage: envoy-sched-drive.sh <out-dir> <requests>
# client_p is envoy-client.cpp with the connect retry raised from 200x1ms to 60000x1ms.
E=${ENVOY_DIR:-$HOME/wbapps-p1/envoy}
WB=${WB_DIR:-$HOME/wb-src105}
OUT="$1"; N="${2:-1}"
mkdir -p "$OUT"
pkill -f "$E/envoy" 2>/dev/null; pkill -f "$E/upstream" 2>/dev/null
$E/upstream & UP=$!
cd "$WB" || exit 1
timeout 1500 ./wb run --seed 7 --repeat 1 --sched --trace-dir "$OUT" -- \
  "$E/envoy" -c "$E/envoy.yaml" -l error --base-id 0 > "$OUT/wb.out" 2>&1 &
WB_PID=$!
for i in $(seq 1 3000); do (echo > /dev/tcp/127.0.0.1/29000) 2>/dev/null && break; sleep 0.1; done
"$E/client_p" "$N" 29001 > "$OUT/client.out" 2>&1
curl -sS -m 30 -X POST http://127.0.0.1:29001/quitquitquit >/dev/null 2>&1
wait $WB_PID; RC=$?
kill $UP 2>/dev/null
echo "drive rc=$RC"
cat "$OUT/wb.out"
cat "$OUT/client.out"

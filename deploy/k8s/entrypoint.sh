#!/bin/sh
# wb-entrypoint — one deterministic run in a pod.
#
#   Chaos Mesh CR  --wb seed from-chaosmesh-->  detsim-seed v1
#                  --wb run --repeat 2-->      trace + trace hash + RESULT: MATCH|DIVERGED
#
# The verdict and the hashes are also written to the Kubernetes termination message
# (/dev/termination-log), so the Job result is readable with kubectl without logs.
set -u

CHAOS_FILE="${CHAOS_FILE:-/chaos/chaos.yaml}"
SEED_FILE="${SEED_FILE:-/work/seed.seed}"
WB_WORKDIR="${WB_WORKDIR:-/work}"
WB_REPEAT="${WB_REPEAT:-2}"
WB_EXPECT_EXIT="${WB_EXPECT_EXIT:-}"
TERMINATION_LOG="${TERMINATION_LOG:-/dev/termination-log}"

verdict() { printf '%s\n' "$1" > "$TERMINATION_LOG" 2>/dev/null || true; }

mkdir -p "$WB_WORKDIR"

if [ ! -s "$CHAOS_FILE" ]; then
  echo "wb: no chaos document at $CHAOS_FILE"
  verdict "RESULT: ERROR no-chaos-document"
  exit 2
fi

echo "== wb seed from-chaosmesh $CHAOS_FILE"
if ! wb seed from-chaosmesh "$CHAOS_FILE" -o "$SEED_FILE"; then
  echo "RESULT: REFUSED"
  verdict "RESULT: REFUSED"
  exit 2
fi
cat "$SEED_FILE"

echo "== wb run --seedfile $SEED_FILE --repeat $WB_REPEAT -- $*"
if [ -n "$WB_EXPECT_EXIT" ]; then
  wb run --seedfile "$SEED_FILE" --repeat "$WB_REPEAT" --cwd "$WB_WORKDIR" --expect-exit "$WB_EXPECT_EXIT" -- "$@" > "$WB_WORKDIR/run.log" 2>&1
else
  wb run --seedfile "$SEED_FILE" --repeat "$WB_REPEAT" --cwd "$WB_WORKDIR" -- "$@" > "$WB_WORKDIR/run.log" 2>&1
fi
rc=$?
cat "$WB_WORKDIR/run.log"

res=$(grep -m1 '^RESULT:' "$WB_WORKDIR/run.log" | awk '{print $2}')
plan=$(grep -m1 '^seed ' "$WB_WORKDIR/run.log" | sed -n 's/.*plan=\([0-9a-f]\{16\}\).*/\1/p')
trace=$(grep -m1 '^rep1' "$WB_WORKDIR/run.log" | sed -n 's/.*hash=\([0-9a-f]\{16\}\).*/\1/p')

line="RESULT: ${res:-ERROR} plan=${plan:-?} trace-hash=${trace:-?} repeats=${WB_REPEAT}"
echo "$line"
verdict "$line"
exit $rc

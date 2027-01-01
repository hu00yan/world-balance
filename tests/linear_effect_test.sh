#!/bin/bash
set -euo pipefail
FTLC=${FTLC:-ftlc}
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
OUT="$(mktemp -d /tmp/wb-linear-effect.XXXXXX)"
trap 'rm -rf "$OUT"' EXIT
$FTLC -std=gnu++23 -O2 -I. tests/linear_effect.cpp -o "$OUT/linear_effect"
"$OUT/linear_effect"
for neg in tests/linear_effect_neg_copy.cpp tests/linear_effect_neg_lvalue.cpp; do
  if $FTLC -std=gnu++23 -fsyntax-only -I. "$neg" >"$OUT/neg.log" 2>&1; then
    echo "ERROR: $neg compiled (misuse must be a compile error)" >&2
    exit 1
  fi
  echo "PASS compile-time rejection: $neg"
done
echo "linear effect handle test: OK"

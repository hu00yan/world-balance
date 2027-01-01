#!/usr/bin/env bash
# Code-level refinement proof: oracle/src/inv.cpp ↔ formal/Oracle.lean.
#
# cbmc proves, for all nondeterministic observations/actions, that the actual
# implementation's violation counters equal the negated Lean predicates
# (`OracleCore.cFire*_refines` gives the definition-level link).
set -euo pipefail
cd "$(dirname "$0")"

if ! command -v cbmc >/dev/null 2>&1; then
  if [ "${WB_REQUIRE_CBMC:-0}" = "1" ]; then
    echo "ERROR: cbmc is required for the refinement proof but is not installed" >&2
    exit 3
  fi
  echo "[cbmc] NOT MEASURED — cbmc not installed (CI sets WB_REQUIRE_CBMC=1)"
  exit 0
fi

out=$(cbmc --cpp11 --function main inv_refinement.cpp 2>&1) || {
  echo "$out" >&2
  exit 1
}
echo "$out" | tail -12
echo "$out" | grep -q 'VERIFICATION SUCCESSFUL' || {
  echo "ERROR: CBMC refinement proof failed" >&2
  exit 1
}
n=$(echo "$out" | grep -c 'main\.assertion\..*: SUCCESS' || true)
if [ "$n" -ne 7 ]; then
  echo "ERROR: expected 7 refinement assertions, got $n" >&2
  exit 1
fi
echo "[cbmc] inv.cpp refinement: $n/7 assertions proved (VERIFICATION SUCCESSFUL)"

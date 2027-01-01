#!/usr/bin/env bash
# Code-level refinement proofs:
#   inv.cpp        ↔ formal/Oracle.lean   (all observations/actions)
#   seed_core.h    ↔ formal/Seed*.lean    (canonical lines, sort, FNV hash)
#   vclock_core.h  ↔ formal/Clock.lean    (jump, delay, sleep-skip, timers, windows)
#   fault_core.h   ↔ formal/Fault.lean    (window, count, seeded pct roll)
#   trace_decide.h ↔ decision table in harness/src/detsim_ptrace.c
#   ptrace_state.h ↔ per-syscall event selection/state machine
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

run_proof() {
  name="$1"; file="$2"; want="$3"; shift 3
  out=$(cbmc --cpp11 "$@" --function main "$file" 2>&1) || {
    echo "$out" >&2
    exit 1
  }
  echo "$out" | tail -14
  echo "$out" | grep -q 'VERIFICATION SUCCESSFUL' || {
    echo "ERROR: CBMC $name refinement proof failed" >&2
    exit 1
  }
  n=$(echo "$out" | grep -c 'main\.assertion\..*: SUCCESS' || true)
  if [ "$n" -lt "$want" ]; then
    echo "ERROR: $name expected >= $want assertions, got $n" >&2
    exit 1
  fi
  echo "[cbmc] $name refinement: $n assertions proved (VERIFICATION SUCCESSFUL)"
}

run_proof "seed_grammar.h" seed_grammar_refinement.cpp 96
run_proof "kfault_core.h" kfault_refinement.cpp 8
run_proof "inv.cpp" inv_refinement.cpp 7
run_proof "seed_core.h" seed_core_refinement.cpp 8 --unwind 120
run_proof "vclock_core.h" timer_refinement.cpp 17 --unwind 20
run_proof "timerq_core.h" timerq_refinement.cpp 21 --unwind 12
run_proof "eff_core.h" eff_refinement.cpp 22 --unwind 8
run_proof "fault_core.h" fault_refinement.cpp 14 --unwind 20
run_proof "trace_decide.h" trace_refinement.cpp 28 --unwind 20
run_proof "ptrace_state.h" ptrace_state_refinement.cpp 13 --unwind 20

#!/usr/bin/env bash
# Machine-check every formal artefact in formal/ and the Python differential.
# Fails (non-zero) on any build error, any `sorryAx`, a false witness, or a
# hash/canonical-text mismatch between the Lean model and seed/detsim_seed.py.
set -euo pipefail
cd "$(dirname "$0")"

echo "== lake build (Detsim, Seed, Oracle, seedhash, oracle-verify)"
lake build

echo "== axiom audit (Axioms.lean)"
audit=$(lake env lean Axioms.lean)
echo "$audit"
if echo "$audit" | grep -q "sorryAx"; then
  echo "ERROR: a theorem depends on sorryAx" >&2
  exit 1
fi

echo "== seed grammar table: Lean equivalence"
lake env lean SeedGrammarTable.lean

echo "== seed grammar table: generated files up to date"
python3 ../seed/gen_seed_grammar.py >/dev/null
git diff --exit-code -- ../shared/seed_grammar.h ../seed/seed_grammar_gen.py SeedGrammarTable.lean cbmc/seed_grammar_refinement.cpp

echo "== oracle invariant witnesses"
./.lake/build/bin/oracle-verify

echo "== differential hash check: Lean vs Python"
python3 diff_seed_hash.py

echo "== generated seed parser differential: wb vs Python"
python3 diff/seed_parse_diff.py

echo "== C↔Lean glob vector check: disk.errno path matching"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}" python3 diff/glob_diff.py

echo "== empirical Cov table: Cov.lean literals vs covloop/README.md"
python3 diff_cov_table.py

echo "== task_prio vectors: SchedPick.lean vs kernel detsched2.bpf.c constants"
python3 diff_task_prio.py

echo "== differential semantics: real kernel vs virtual component"
python3 diff/semantic_diff.py

echo "== generated differential: shared/ptrace_state.h selectors"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}" python3 diff/ptrace_state_diff.py
echo "== three-way composition diff: C ↔ Python ↔ Lean"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}" python3 diff/compose_diff.py

echo "== FTLC selftest: shared/eff_core.h"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}"
"$FTLC" -std=c11 -O1 -o /tmp/eff_selftest cbmc/eff_selftest.c
/tmp/eff_selftest

echo "== CBMC: inv.cpp ↔ Oracle.lean code-level refinement"
WB_REQUIRE_CBMC="${WB_REQUIRE_CBMC:-0}" bash cbmc/run.sh

echo "verify: ALL OK"

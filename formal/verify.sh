#!/usr/bin/env bash
# Machine-check every formal artefact in formal/ and the C++ differential.
# Fails (non-zero) on any build error, any `sorryAx`, a false witness, or a
# hash/canonical-text mismatch between the Lean model and the seed twin.
set -euo pipefail
cd "$(dirname "$0")"
FTLC="${FTLC:-$(command -v ftlc 2>/dev/null || echo "$HOME/ftlc")}"
export FTLC

echo "== FTLC build of the differential tools (C++23, FTLC only)"
mkdir -p bin diff/bin ../seed/bin
"$FTLC" -std=gnu++23 -O2 -o ../seed/bin/gen_seed_grammar ../seed/gen_seed_grammar.cpp
"$FTLC" -std=gnu++23 -O2 -o ../seed/bin/seed_twin ../seed/seed_twin.cpp
for t in diff_seed_hash diff_cov_table diff_task_prio gen_chaosmesh_vectors; do
  "$FTLC" -std=gnu++23 -O2 -o "bin/$t" "$t.cpp"
done
for t in seed_parse_diff glob_diff compose_diff ptrace_state_diff semantic_diff; do
  "$FTLC" -std=gnu++23 -O2 -o "diff/bin/$t" "diff/$t.cpp"
done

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
../seed/bin/gen_seed_grammar >/dev/null
git diff --exit-code -- ../shared/seed_grammar.h SeedGrammarTable.lean cbmc/seed_grammar_refinement.cpp

echo "== oracle invariant witnesses"
./.lake/build/bin/oracle-verify

echo "== differential hash check: Lean vs seed twin"
./bin/diff_seed_hash

echo "== generated seed parser differential: wb vs seed twin"
./diff/bin/seed_parse_diff

echo "== C↔Lean glob vector check: disk.errno path matching"
./diff/bin/glob_diff

echo "== empirical Cov table: Cov.lean literals vs covloop/README.md"
./bin/diff_cov_table

echo "== task_prio vectors: SchedPick.lean vs kernel detsched2.bpf.c constants"
./bin/diff_task_prio

echo "== differential semantics: real kernel vs virtual component"
./diff/bin/semantic_diff

echo "== generated differential: shared/ptrace_state.h selectors"
./diff/bin/ptrace_state_diff
echo "== three-way composition diff: C ↔ seed twin ↔ Lean"
./diff/bin/compose_diff

echo "== FTLC selftest: shared/eff_core.h"
"$FTLC" -std=c11 -O1 -o /tmp/eff_selftest cbmc/eff_selftest.c
/tmp/eff_selftest

echo "== CBMC: inv.cpp ↔ Oracle.lean code-level refinement"
WB_REQUIRE_CBMC="${WB_REQUIRE_CBMC:-0}" bash cbmc/run.sh

echo "verify: ALL OK"

#!/usr/bin/env python3
"""Single source of truth: seed/seed_grammar.table.
Generates shared/seed_grammar.h, seed/seed_grammar_gen.py,
formal/SeedGrammarTable.lean and formal/cbmc/seed_grammar_refinement.cpp."""
import os
from pathlib import Path
ROOT = Path(__file__).resolve().parent.parent
def load():
    rows = []
    for line in (ROOT / "seed/seed_grammar.table").read_text().splitlines():
        if not line.strip(): continue
        op, toks = line.strip().split("|", 1)
        rows.append((op, [t.strip() for t in toks.split(",") if t.strip()]))
    return rows

def c_ident(op):
    return op.rstrip(".").replace(".", "_").replace("-", "_")

def gen_header(rows):
    lines = [
        "/* seed_grammar.h — pure grammar table for detsim-seed v1 event lines.",
        " * GENERATED from seed/seed_grammar.table; do not edit by hand. */",
        "#ifndef DETSIM_SEED_GRAMMAR_H", "#define DETSIM_SEED_GRAMMAR_H",
        "#include <string.h>", "",
        "enum sg_op_kind {", "  SG_UNKNOWN = 0,"]
    for i, (op, _) in enumerate(rows, 1):
        lines.append(f"  SG_{c_ident(op).upper()},")
    lines += ["};", "", "static inline int sg_op_kind(const char *op) {",
              "  if (!op) return SG_UNKNOWN;"]
    for op, _ in rows:
        if op.endswith("."):
            lines.append(f'  if (!strncmp(op, "{op}", {len(op)})) return SG_{c_ident(op).upper()};')
        else:
            lines.append(f'  if (!strcmp(op, "{op}")) return SG_{c_ident(op).upper()};')
    lines += ["  return SG_UNKNOWN;", "}", "",
              "static inline int sg_op_known(const char *op) {",
              "  return sg_op_kind(op) != SG_UNKNOWN;", "}", "",
              "static inline int sg_token_allowed_kind(int kind, const char *k) {",
              "  if (!k) return 0;", "  switch (kind) {"]
    for op, toks in rows:
        cond = " || ".join(f'!strcmp(k, "{t}")' for t in toks) or "0"
        lines.append(f"    case SG_{c_ident(op).upper()}: return {cond};")
    lines += ["    default: return 0;", "  }", "}", "",
              "static inline int sg_token_allowed(const char *op, const char *k) {",
              "  return sg_token_allowed_kind(sg_op_kind(op), k);", "}", "", "#endif", ""]
    (ROOT / "shared/seed_grammar.h").write_text("\n".join(lines))

def gen_python(rows):
    out = ["# GENERATED from seed/seed_grammar.table; do not edit by hand.",
           "ALLOWED_TOKENS = {"]
    for op, toks in rows:
        out.append('    %r: %r,' % (op, tuple(toks)))
    out.append("}")
    (ROOT / "seed/seed_grammar_gen.py").write_text("\n".join(out) + "\n")

def gen_lean(rows):
    pairs = []
    for op, toks in rows:
        for t in toks:
            pairs.append((op, t, True))
    # wrong tokens spot-checked against every op
    wrong = ["bogus_token", "value", "path", "until", "at", "actor", "pct", "signal", "ms", "errno", "ops", "count"]
    for op, toks in rows:
        for t in wrong:
            if t not in toks:
                pairs.append((op, t, False))
    out = ["import SeedGrammar", "open DetsimSeedGrammar", "",
           "def grammarPairs : List (String × String × Bool) := ["]
    for op, t, exp in pairs:
        out.append('  ("%s", "%s", %s),' % (op, t, "true" if exp else "false"))
    out += ["]", "",
            "theorem grammarPairs_ok :",
            "    grammarPairs.all (fun (op, tok, exp) => accept op [tok] == exp) = true := by",
            "  native_decide", ""]
    (ROOT / "formal/SeedGrammarTable.lean").write_text("\n".join(out))

def gen_cbmc(rows):
    lines = ["#include \"../../shared/seed_grammar.h\"", "int main(void) {"]
    n = 0
    for op, toks in rows:
        for t in toks:
            lines.append(f'  __CPROVER_assert(sg_token_allowed("{op}", "{t}") == 1, "{op}:{t} allowed");')
            n += 1
        for t in ["bogus_token", "value", "path", "until", "at", "actor", "pct", "signal", "ms", "errno", "ops", "count"]:
            if t not in toks:
                lines.append(f'  __CPROVER_assert(sg_token_allowed("{op}", "{t}") == 0, "{op}:{t} rejected");')
                n += 1
    lines += ["  __CPROVER_assert(sg_op_known(\"bogus.op\") == 0, \"unknown op rejected\");",
              "  __CPROVER_assert(sg_op_known(\"effect.clock\") == 1, \"effect prefix accepted\");",
              "  return 0;", "}", ""]
    (ROOT / "formal/cbmc/seed_grammar_refinement.cpp").write_text("\n".join(lines))
    return n

if __name__ == "__main__":
    rows = load()
    gen_header(rows)
    gen_python(rows)
    gen_lean(rows)
    n = gen_cbmc(rows)
    print(f"gen_seed_grammar: generated {len(rows)} ops, {n} CBMC assertions")

// gen_seed_grammar.cpp — single source of truth: seed/seed_grammar.table.
// Generates shared/seed_grammar.h, formal/SeedGrammarTable.lean and
// formal/cbmc/seed_grammar_refinement.cpp (ported from gen_seed_grammar.py).
#include "../tools/wb_util.hpp"

#include <cstdio>
#include <string>
#include <tuple>
#include <vector>

using namespace wbu;

namespace {

std::string c_ident(const std::string& op) {
    std::string r = op;
    while (!r.empty() && r.back() == '.') r.pop_back();
    std::string out;
    for (char c : r) {
        if (c == '.') out.push_back('_');
        else if (c == '-') out.push_back('_');
        else out.push_back(c);
    }
    return out;
}

std::string upper(std::string s) {
    for (auto& c : s) c = (char)std::toupper((unsigned char)c);
    return s;
}

std::string root_of_exe() {
    // seed/bin/gen_seed_grammar -> repo root
    return dir_name(dir_name(exe_dir()));
}

}  // namespace

int main() {
    std::string root = root_of_exe();
    std::string text;
    if (!read_file(join_path(root, "seed/seed_grammar.table"), text)) {
        // allow running from the repository root
        root = cwd_str();
        if (!read_file(join_path(root, "seed/seed_grammar.table"), text)) {
            std::fprintf(stderr, "gen_seed_grammar: cannot read seed/seed_grammar.table\n");
            return 1;
        }
    }
    std::vector<std::pair<std::string, std::vector<std::string>>> rows;
    for (auto& raw : split_lines(text)) {
        std::string line = trim(raw);
        if (line.empty()) continue;
        auto bar = line.find('|');
        if (bar == std::string::npos) continue;
        std::string op = trim(line.substr(0, bar));
        std::vector<std::string> toks;
        for (auto& t : split(line.substr(bar + 1), ',')) {
            std::string tt = trim(t);
            if (!tt.empty()) toks.push_back(tt);
        }
        rows.push_back({op, toks});
    }
    // shared/seed_grammar.h
    {
        std::string out;
        out += "/* seed_grammar.h — pure grammar table for detsim-seed v1 event lines.\n";
        out += " * GENERATED from seed/seed_grammar.table; do not edit by hand. */\n";
        out += "#ifndef DETSIM_SEED_GRAMMAR_H\n#define DETSIM_SEED_GRAMMAR_H\n#include <string.h>\n\n";
        out += "enum sg_op_kind {\n  SG_UNKNOWN = 0,\n";
        for (auto& r : rows) out += "  SG_" + upper(c_ident(r.first)) + ",\n";
        out += "};\n\nstatic inline int sg_op_kind(const char *op) {\n  if (!op) return SG_UNKNOWN;\n";
        for (auto& r : rows) {
            const std::string& op = r.first;
            if (!op.empty() && op.back() == '.') {
                out += "  if (!strncmp(op, \"" + op + "\", " + std::to_string(op.size()) + ")) return SG_" +
                       upper(c_ident(op)) + ";\n";
            } else {
                out += "  if (!strcmp(op, \"" + op + "\")) return SG_" + upper(c_ident(op)) + ";\n";
            }
        }
        out += "  return SG_UNKNOWN;\n}\n\nstatic inline int sg_op_known(const char *op) {\n";
        out += "  return sg_op_kind(op) != SG_UNKNOWN;\n}\n\n";
        out += "static inline int sg_token_allowed_kind(int kind, const char *k) {\n  if (!k) return 0;\n  switch (kind) {\n";
        for (auto& r : rows) {
            std::string cond;
            for (size_t i = 0; i < r.second.size(); i++) {
                if (i) cond += " || ";
                cond += "!strcmp(k, \"" + r.second[i] + "\")";
            }
            if (cond.empty()) cond = "0";
            out += "    case SG_" + upper(c_ident(r.first)) + ": return " + cond + ";\n";
        }
        out += "    default: return 0;\n  }\n}\n\n";
        out += "static inline int sg_token_allowed(const char *op, const char *k) {\n";
        out += "  return sg_token_allowed_kind(sg_op_kind(op), k);\n}\n\n#endif\n";
        write_file(join_path(root, "shared/seed_grammar.h"), out);
    }
    // formal/SeedGrammarTable.lean
    {
        std::vector<std::tuple<std::string, std::string, bool>> pairs;
        for (auto& r : rows)
            for (auto& t : r.second) pairs.push_back({r.first, t, true});
        const std::vector<std::string> wrong = {"bogus_token", "value", "path", "until", "at", "actor",
                                                "pct", "signal", "ms", "errno", "ops", "count"};
        for (auto& r : rows) {
            for (auto& t : wrong) {
                if (std::find(r.second.begin(), r.second.end(), t) == r.second.end())
                    pairs.push_back({r.first, t, false});
            }
        }
        std::string out;
        out += "import SeedGrammar\nopen DetsimSeedGrammar\n\n";
        out += "def grammarPairs : List (String × String × Bool) := [\n";
        for (auto& p : pairs) {
            out += "  (\"" + std::get<0>(p) + "\", \"" + std::get<1>(p) + "\", " +
                   (std::get<2>(p) ? "true" : "false") + "),\n";
        }
        out += "]\n\n";
        out += "theorem grammarPairs_ok :\n";
        out += "    grammarPairs.all (fun (op, tok, exp) => accept op [tok] == exp) = true := by\n";
        out += "  native_decide\n";
        write_file(join_path(root, "formal/SeedGrammarTable.lean"), out);
    }
    // formal/cbmc/seed_grammar_refinement.cpp
    int n = 0;
    {
        std::string out = "#include \"../../shared/seed_grammar.h\"\nint main(void) {\n";
        const std::vector<std::string> wrong = {"bogus_token", "value", "path", "until", "at", "actor",
                                                "pct", "signal", "ms", "errno", "ops", "count"};
        for (auto& r : rows) {
            for (auto& t : r.second) {
                out += "  __CPROVER_assert(sg_token_allowed(\"" + r.first + "\", \"" + t + "\") == 1, \"" +
                       r.first + ":" + t + " allowed\");\n";
                n++;
            }
            for (auto& t : wrong) {
                if (std::find(r.second.begin(), r.second.end(), t) != r.second.end()) continue;
                out += "  __CPROVER_assert(sg_token_allowed(\"" + r.first + "\", \"" + t + "\") == 0, \"" +
                       r.first + ":" + t + " rejected\");\n";
                n++;
            }
        }
        out += "  __CPROVER_assert(sg_op_known(\"bogus.op\") == 0, \"unknown op rejected\");\n";
        out += "  __CPROVER_assert(sg_op_known(\"effect.clock\") == 1, \"effect prefix accepted\");\n";
        out += "  return 0;\n}\n";
        write_file(join_path(root, "formal/cbmc/seed_grammar_refinement.cpp"), out);
    }
    std::printf("gen_seed_grammar: generated %zu ops, %d CBMC assertions\n", rows.size(), n);
    return 0;
}

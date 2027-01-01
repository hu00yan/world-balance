// glob_diff.cpp — C <-> Lean vector check for disk.errno path glob matching
// (ported from formal/diff/glob_diff.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace wbu;

namespace {
std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }  // formal/diff/bin -> root
}  // namespace

int main() {
    std::string root = root_dir();
    std::string formal = root + "/formal";
    std::string ftlc = std::getenv("FTLC") ? std::getenv("FTLC") : "ftlc";
    Rng rnd(20270104);
    std::string alphabet = "ab/*?", chars = "ab/";
    std::vector<std::pair<std::string, std::string>> pairs;
    for (int i = 0; i < 600; i++) {
        std::string p, s;
        int lp = 1 + (int)rnd.below(6), ls = 1 + (int)rnd.below(6);
        for (int j = 0; j < lp; j++) p.push_back(alphabet[rnd.below(alphabet.size())]);
        for (int j = 0; j < ls; j++) s.push_back(chars[rnd.below(chars.size())]);
        pairs.push_back({p, s});
    }
    std::vector<std::string> inp;
    inp.push_back(std::to_string(pairs.size()));
    for (auto& pr : pairs) inp.push_back(pr.first + " " + pr.second);
    std::string cbin = "/tmp/wb-glob-selftest";
    std::string out;
    if (run_capture({ftlc, "-o", cbin, formal + "/diff/glob_selftest.c"}, out) != 0) {
        std::printf("glob_selftest build failed:\n%s\n", out.c_str());
        return 1;
    }
    if (run_capture({cbin}, out, "", inp) != 0) {
        std::printf("glob_selftest run failed:\n%s\n", out.c_str());
        return 1;
    }
    auto lines = split_lines(out);
    std::vector<int> vals;
    for (auto& line : lines) {
        auto toks = split_ws(line);
        if (toks.size() >= 2) vals.push_back(std::atoi(toks[1].c_str()));
    }
    if (vals.size() != pairs.size()) {
        std::printf("glob_selftest: got %zu values for %zu pairs\n", vals.size(), pairs.size());
        return 1;
    }
    std::string lean = "import Fault\nopen DetsimFault\n\ndef globPairs : List (String × String × Bool) := [\n";
    for (size_t i = 0; i < pairs.size(); i++) {
        lean += "  (\"" + pairs[i].first + "\", \"" + pairs[i].second + "\", " +
                (vals[i] ? "true" : "false") + "),\n";
    }
    lean += "]\n\ntheorem globPairs_ok :\n";
    lean += "    globPairs.all (fun (p, s, b) => globMatch p.toList s.toList == b) = true := by\n";
    lean += "  native_decide\n";
    write_file(formal + "/GlobVectors.lean", lean);
    std::string lout;
    if (run_capture({"lake", "env", "lean", "GlobVectors.lean"}, lout, formal) != 0) {
        std::printf("LEAN GLOB VECTOR FAILED:\n%s\n", lout.c_str());
        return 1;
    }
    std::printf("glob_diff: OK (%zu/%zu C==Lean vectors)\n", pairs.size(), pairs.size());
    return 0;
}

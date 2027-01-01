// compose_diff.cpp — three-way proc/clock/effect composition differential:
// C, C++ driver, Lean (ported from formal/diff/compose_diff.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <tuple>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }

using Ev = std::tuple<int, int, int>;  // kind, start, stop

bool active(const Ev& e, int seq) {
    int s = std::get<1>(e), t = std::get<2>(e);
    return seq >= s && (t == 0 || seq < t);
}

std::vector<int> compose_idx(int seq, const std::vector<Ev>& ev) {
    std::vector<int> out;
    for (int kind : {1, 2}) {
        int idx = -1;
        for (size_t i = 0; i < ev.size(); i++)
            if (std::get<0>(ev[i]) == kind && active(ev[i], seq)) { idx = (int)i; break; }
        out.push_back(idx);
    }
    for (int kind : {3, 4}) {
        int idx = -1;
        for (size_t i = 0; i < ev.size(); i++)
            if (std::get<0>(ev[i]) == kind && active(ev[i], seq)) idx = (int)i;
        out.push_back(idx);
    }
    for (int kind : {5, 6, 7, 8}) {
        int idx = -1;
        for (size_t i = 0; i < ev.size(); i++)
            if (std::get<0>(ev[i]) == kind && active(ev[i], seq)) { idx = (int)i; break; }
        out.push_back(idx);
    }
    return out;
}

}  // namespace

int main() {
    std::string root = root_dir();
    std::string formal = root + "/formal";
    std::string ftlc = std::getenv("FTLC") ? std::getenv("FTLC") : "ftlc";
    Rng rnd(20270102);
    struct Case {
        int seq;
        std::vector<Ev> ev;
    };
    std::vector<Case> cases;
    for (int c = 0; c < 60; c++) {
        Case k;
        k.seq = (int)rnd.below(6);
        int ne = (int)rnd.below(10);
        for (int j = 0; j < ne; j++) {
            int kind = 1 + (int)rnd.below(8);
            int s = (int)rnd.below(4);
            int t = rnd.below(2) == 0 ? 0 : 1 + (int)rnd.below(6);
            k.ev.push_back({kind, s, t});
        }
        cases.push_back(k);
    }
    std::vector<std::string> inp;
    inp.push_back(std::to_string(cases.size()));
    for (auto& c : cases) {
        inp.push_back(std::to_string(c.seq) + " " + std::to_string(c.ev.size()));
        for (auto& e : c.ev)
            inp.push_back(std::to_string(std::get<0>(e)) + " " + std::to_string(std::get<1>(e)) + " " +
                          std::to_string(std::get<2>(e)));
    }
    std::string cbin = "/tmp/wb-compose-selftest";
    std::string out;
    if (run_capture({ftlc, "-o", cbin, formal + "/diff/compose_selftest.c"}, out) != 0) {
        std::printf("compose_selftest build failed:\n%s\n", out.c_str());
        return 1;
    }
    if (run_capture({cbin}, out, "", inp) != 0) {
        std::printf("compose_selftest run failed:\n%s\n", out.c_str());
        return 1;
    }
    auto c_lines = split_lines(out);
    for (size_t i = 0; i < cases.size(); i++) {
        auto want = compose_idx(cases[i].seq, cases[i].ev);
        auto toks = split_ws(c_lines[i]);
        std::vector<int> cgot;
        for (size_t j = 1; j < toks.size(); j++) cgot.push_back(std::atoi(toks[j].c_str()));
        if (cgot != want) {
            std::printf("C/PY MISMATCH %zu\n", i);
            return 1;
        }
    }
    std::string lp = formal + "/diff/_compose_check.lean";
    std::string lines =
        "import Fault\nopen DetsimFault\ndef ev (k : Kind) (s t : Nat) : Event := "
        "{kind := k, start := s, stop := t, count := 0, pct := 0, path := \"\"}\n";
    const char* names[] = {".clockJump", ".diskErrno", ".netLoss", ".netDelay",
                           ".procKill", ".procPause", ".schedPick", ".effect"};
    for (size_t i = 0; i < cases.size(); i++) {
        std::string es;
        for (size_t j = 0; j < cases[i].ev.size(); j++) {
            if (j) es += ", ";
            es += std::string("ev ") + names[std::get<0>(cases[i].ev[j]) - 1] + " " +
                  std::to_string(std::get<1>(cases[i].ev[j])) + " " +
                  std::to_string(std::get<2>(cases[i].ev[j]));
        }
        auto want = compose_idx(cases[i].seq, cases[i].ev);
        std::string w = "[";
        for (size_t j = 0; j < want.size(); j++) {
            if (j) w += ", ";
            w += want[j] < 0 ? "none" : "some " + std::to_string(want[j]);
        }
        w += "]";
        lines += "example : composeIdx [" + es + "] " + std::to_string(cases[i].seq) + " = " + w +
                 " := by native_decide\n";
    }
    write_file(lp, lines);
    std::string lout;
    int rc = run_capture({"lake", "env", "lean", "diff/_compose_check.lean"}, lout, formal);
    remove_file(lp);
    if (rc != 0) {
        std::printf("LEAN FAILED:\n%s\n", lout.c_str());
        return 1;
    }
    std::printf("compose_diff: OK (%zu/%zu C==C++==Lean)\n", cases.size(), cases.size());
    return 0;
}

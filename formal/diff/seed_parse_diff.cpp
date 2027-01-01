// seed_parse_diff.cpp — generated parser differential: wb seed parser vs the
// C++ seed twin (ported from formal/diff/seed_parse_diff.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }

std::string pick(Rng& rng, const std::vector<std::string>& v) { return v[rng.below(v.size())]; }

}  // namespace

int main() {
    std::string root = root_dir();
    std::string WB = root + "/wb";
    std::string TWIN = root + "/seed/bin/seed_twin";
    if (!path_exists(WB)) {
        std::printf("seed_parse_diff: SKIP (wb not built)\n");
        return 0;
    }
    Rng rnd(20270103);
    std::vector<std::string> cases;
    for (int k = 0; k < 120; k++) {
        std::string op = pick(rnd, {"clock.jump", "disk.errno", "net.loss", "net.delay",
                                    "sched.pick", "proc.kill", "proc.pause", "effect.rand"});
        std::string line;
        if (op == "clock.jump") {
            line = "clock.jump at=" + std::to_string(rnd.range(1, 30)) + " ms=" +
                   std::to_string(rnd.range(0, 10000));
        } else if (op == "disk.errno") {
            line = "disk.errno at=" + std::to_string(rnd.range(1, 30)) + " errno=" +
                   pick(rnd, {"EIO", "EINVAL", "5"}) + " ops=" +
                   pick(rnd, {"write", "fsync", "write,fsync"}) + " count=" +
                   std::to_string(rnd.range(0, 4));
            if (rnd.real() < 0.3) line += " pct=" + pick(rnd, {"1", "50", "99"});
            if (rnd.real() < 0.3) line += " path=" + pick(rnd, {"/tmp/x", "/data/*"});
        } else if (op == "net.loss") {
            line = "net.loss at=" + std::to_string(rnd.range(1, 30)) + " pct=" +
                   std::to_string(rnd.range(1, 100));
        } else if (op == "net.delay") {
            line = "net.delay at=" + std::to_string(rnd.range(1, 30)) + " ms=" +
                   std::to_string(rnd.range(0, 500));
        } else if (op == "sched.pick") {
            line = "sched.pick actor=" + std::to_string(rnd.range(0, 4)) + " at=" +
                   std::to_string(rnd.range(1, 30));
        } else if (op == "proc.kill") {
            line = "proc.kill at=" + std::to_string(rnd.range(1, 30)) + " actor=" +
                   std::to_string(rnd.range(0, 4)) + " count=" + std::to_string(rnd.range(0, 4)) +
                   " signal=" + pick(rnd, {"0", "9", "15"});
        } else if (op == "proc.pause") {
            line = "proc.pause at=" + std::to_string(rnd.range(1, 30)) + " actor=" +
                   std::to_string(rnd.range(0, 4)) + " until=" + std::to_string(rnd.range(1, 40));
        } else {
            line = "effect.rand at=" + std::to_string(rnd.range(1, 30)) + " value=" +
                   std::to_string(rnd.range(0, 999));
        }
        if (rnd.real() < 0.45) {
            int kind = (int)rnd.below(4);
            if (kind == 0) {
                auto p = line.find(op);
                if (p != std::string::npos) line.replace(p, op.size(), "bogus.op");
            } else if (kind == 1) line += " mystery=1";
            else if (kind == 2) line += " at=notnum";
            else line = split_ws(line)[0] + " at=";
        }
        cases.push_back(line);
    }
    std::string td = "/tmp/wb-seed-parse-" + std::to_string((long long)getpid());
    make_dirs(td);
    for (size_t i = 0; i < cases.size(); i++) {
        std::string path = td + "/c" + std::to_string(i) + ".seed";
        write_file(path, "# detsim-seed v1 seed=1\n" + cases[i] + "\n");
        std::string wout, pout;
        int wrc = run_capture({WB, "seed", "check", path}, wout);
        int prc = run_capture({TWIN, "hash", path}, pout);
        bool wok = wrc == 0, pok = prc == 0;
        if (wok != pok) {
            std::printf("ACCEPT MISMATCH %zu '%s' wb=%d twin=%d\n", i, cases[i].c_str(), wrc, prc);
            return 1;
        }
        if (wok) {
            std::string w = trim(wout);
            auto hp = w.rfind("hash=");
            if (hp != std::string::npos) {
                auto rest = w.substr(hp + 5);
                w = split_ws(rest)[0];
            }
            std::string p = trim(split_lines(pout).empty() ? "" : split_lines(pout)[0]);
            if (w != p) {
                std::printf("HASH MISMATCH %zu '%s' %s %s\n", i, cases[i].c_str(), w.c_str(), p.c_str());
                return 1;
            }
        }
    }
    std::printf("seed_parse_diff: OK (%zu/%zu generated cases)\n", cases.size(), cases.size());
    return 0;
}

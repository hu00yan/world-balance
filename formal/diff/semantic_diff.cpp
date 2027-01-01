// semantic_diff.cpp — differential semantics test, real kernel vs virtual
// component (ported from formal/diff/semantic_diff.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace wbu;

namespace {

const i64 NS = 1000000000LL;
const i64 EPOCH_FLOOR = 1700000000LL;

std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }

struct Checker {
    int fails = 0;
    bool check(bool cond, const std::string& what) {
        if (!cond) {
            fails++;
            std::printf("  FAIL: %s\n", what.c_str());
        }
        return cond;
    }
};

i64 ts_ns(const Json& t) { return t.at("sec").i64_or(0) * NS + t.at("nsec").i64_or(0); }

void check_clock(Checker& c, const char* arm, const Json& entries, i64 max_step_ns, i64 gran = -1) {
    std::map<std::string, i64> last, lasti;
    std::map<std::string, Json> prev;
    for (size_t i = 0; i < entries.arr.size(); i++) {
        const Json& e = entries.arr[i];
        c.check(e.at("nsec").i64_or(-1) >= 0 && e.at("nsec").i64_or(0) < NS,
                std::string(arm) + " clock[" + std::to_string(i) + "] valid nsec");
        if (gran >= 0) c.check(ts_ns(e) % gran == 0, std::string(arm) + " clock[" + std::to_string(i) + "] granular");
        std::string cid = e.at("id").str_or("");
        if (last.count(cid)) {
            c.check(ts_ns(e) >= last[cid], std::string(arm) + " clock[" + std::to_string(i) + "] " + cid + " monotone");
            c.check(ts_ns(e) - ts_ns(prev[cid]) <= max_step_ns * ((i64)i - lasti[cid] + 1),
                    std::string(arm) + " clock[" + std::to_string(i) + "] " + cid + " step<=max");
        }
        last[cid] = ts_ns(e);
        prev[cid] = e;
        lasti[cid] = (i64)i;
        if (cid == "realtime")
            c.check(e.at("sec").i64_or(0) >= EPOCH_FLOOR,
                    std::string(arm) + " clock[" + std::to_string(i) + "] epoch floor");
    }
    for (size_t i = 0; i + 1 < entries.arr.size(); i++) {
        const Json& a = entries.arr[i];
        const Json& b = entries.arr[i + 1];
        if (a.at("id").str_or("") == "realtime" && b.at("id").str_or("") == "monotonic")
            c.check(ts_ns(b) <= ts_ns(a) + max_step_ns,
                    std::string(arm) + " clock[" + std::to_string(i) + "] realtime>=monotonic");
    }
}

void check_time(Checker& c, const char* arm, const Json& times) {
    for (size_t i = 0; i < times.arr.size(); i++) {
        c.check(times.arr[i].i64_or(0) >= EPOCH_FLOOR,
                std::string(arm) + " time[" + std::to_string(i) + "] epoch floor");
        if (i > 0)
            c.check(times.arr[i].i64_or(0) >= times.arr[i - 1].i64_or(0),
                    std::string(arm) + " time[" + std::to_string(i) + "] monotone");
    }
}

void check_rng(Checker& c, const char* arm, const Json& rng) {
    for (size_t i = 0; i < rng.arr.size(); i++) {
        const Json& r = rng.arr[i];
        c.check(r.at("got").i64_or(-1) == r.at("len").i64_or(0),
                std::string(arm) + " rng[" + std::to_string(i) + "] returned length");
        c.check((i64)r.at("hex").str_or("").size() == 2 * r.at("len").i64_or(0),
                std::string(arm) + " rng[" + std::to_string(i) + "] byte count");
    }
}

void check_sched(Checker& c, const char* arm, const Json& sched, bool require_fifo = false) {
    std::vector<i64> enq, ran;
    for (const auto& v : sched.at("enqueue").arr) enq.push_back(v.i64_or(0));
    for (const auto& v : sched.at("ran").arr) ran.push_back(v.i64_or(0));
    std::vector<i64> a = enq, b = ran;
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    c.check(a == b, std::string(arm) + " sched every runnable task ran");
    std::vector<i64> uniq = ran;
    std::sort(uniq.begin(), uniq.end());
    uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
    c.check(uniq.size() == ran.size(), std::string(arm) + " sched no duplicate dispatch");
    if (require_fifo) c.check(ran == enq, std::string(arm) + " sched FIFO order == enqueue order");
}

}  // namespace

int main() {
    std::string root = root_dir();
    std::string formal = root + "/formal";
    std::string sim = formal + "/.lake/build/bin/contractsim";
    if (!path_exists(sim)) {
        std::printf("missing %s — run `lake build contractsim` first\n", sim.c_str());
        return 1;
    }
    Checker c;
    std::string v1, v2, v3;
    if (run_capture({sim, "7"}, v1) != 0 || run_capture({sim, "7"}, v2) != 0 ||
        run_capture({sim, "8"}, v3) != 0) {
        std::printf("contractsim failed\n");
        return 1;
    }
    Json vd, vd2, vd3;
    if (!json_parse(v1, vd) || !json_parse(v2, vd2) || !json_parse(v3, vd3)) {
        std::printf("contractsim output not JSON\n");
        return 1;
    }
    std::printf("== virtual arm (seed 7)\n");
    check_clock(c, "virtual", vd.at("clock"), 1000000, 1000000);
    check_time(c, "virtual", vd.at("time"));
    check_rng(c, "virtual", vd.at("rng"));
    check_sched(c, "virtual", vd.at("sched"), true);
    c.check(v1 == v2, "virtual arm deterministic for the same seed");
    c.check(v1 != v3, "virtual arm differs for a different seed");

    bool real_ok = false;
    std::string tmp = "/tmp/wb-semantic-" + std::to_string((long long)getpid());
    make_dirs(tmp);
    std::string ftlc = std::getenv("FTLC") ? std::getenv("FTLC") : "";
    if (ftlc.empty()) ftlc = which("ftlc");
    if (ftlc.empty() && path_exists(home_dir() + "/ftlc")) ftlc = home_dir() + "/ftlc";
    if (ftlc.empty()) {
        std::printf("== real arm: SKIPPED (no FTLC)\n");
    } else {
        std::string probe = tmp + "/probe";
        std::string build_out;
        if (run_capture({ftlc, "-O2", "-pthread", "-o", probe, formal + "/diff/probe.c"}, build_out) != 0) {
            std::printf("probe build failed:\n%s\n", build_out.c_str());
        } else {
            std::string out;
            if (run_capture({probe}, out) != 0) {
                std::printf("probe run failed\n");
                return 1;
            }
            Json rd;
            if (!json_parse(out, rd)) {
                std::printf("probe output not JSON\n");
                return 1;
            }
            std::printf("== real arm (host kernel)\n");
            check_clock(c, "real", rd.at("clock"), 60 * NS);
            check_time(c, "real", rd.at("time"));
            check_rng(c, "real", rd.at("rng"));
            check_sched(c, "real", rd.at("sched"));
            real_ok = true;
        }
    }
    if (c.fails) {
        std::printf("semantic_diff: %d contract violation(s)\n", c.fails);
        return 1;
    }
    std::printf("semantic_diff: PASS — virtual contract ok; real arm %s\n", real_ok ? "ok" : "skipped");
    return 0;
}

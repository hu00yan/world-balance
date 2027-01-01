// ptrace_state_diff.cpp — generated differential for shared/ptrace_state.h
// selectors (ported from formal/diff/ptrace_state_diff.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }

u64 roll(u64 seed, u64 seq) {
    u64 h = 0xcbf29ce484222325ULL;
    unsigned char b[16];
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(seed >> (8 * i));
    for (int i = 0; i < 8; i++) b[8 + i] = (unsigned char)(seq >> (8 * i));
    for (int i = 0; i < 16; i++) {
        h ^= b[i];
        h *= 0x100000001b3ULL;
    }
    return h % 100;
}

bool active(const Json& e, i64 seq) {
    i64 at = e.at("at").i64_or(0);
    i64 until = e.at("until").i64_or(0);
    return seq >= at && (until == 0 || seq < until);
}

bool count_allows(i64 used, i64 count) { return count == 0 || used < count; }

bool pct_fires(i64 pct, u64 seed, u64 seq) {
    if (pct == 0) return false;
    return (i64)roll(seed, seq) < pct;
}

bool op_matches(i64 ops, i64 nr) {
    if ((ops & 1) && (nr == 1 || nr == 18)) return true;
    if ((ops & 2) && (nr == 74 || nr == 75 || nr == 277)) return true;
    if ((ops & 4) && (nr == 2 || nr == 257)) return true;
    if ((ops & 8) && (nr == 0 || nr == 17)) return true;
    return false;
}

bool is_stdio(i64 nr, i64 fd) {
    return (nr == 0 || nr == 1 || nr == 17 || nr == 18 || nr == 74 || nr == 75 || nr == 277) &&
           fd >= 0 && fd <= 2;
}

struct Sel {
    int clock_idx = -1; i64 clock_val = 0;
    int nl_idx = -1; i64 nl_val = 0;
    int nd_idx = -1; i64 nd_val = 0;
    int disk_idx = -1; i64 disk_val = 0;
    int pp_idx = -1; i64 pp_val = 0;
    int pk_idx = -1; i64 pk_sig = 0;
    int sched = -1;
    int effect = -1;
};

Sel select_events(std::vector<Json>& ev, i64 seq, u64 seed, i64 nr = 1, i64 fd = 4) {
    Sel out;
    std::vector<int> fired(ev.size(), 0);
    for (size_t i = 0; i < ev.size(); i++) fired[i] = (int)ev[i].at("fired").i64_or(0);
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 1 && !fired[i] && active(ev[i], seq)) {
            fired[i] = 1;
            out.clock_idx = (int)i;
            out.clock_val = ev[i].at("value").i64_or(0);
            break;
        }
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 3 && active(ev[i], seq)) {
            fired[i] = 1;
            out.nl_idx = (int)i;
        }
    }
    if (out.nl_idx >= 0) out.nl_val = ev[out.nl_idx].at("value").i64_or(0);
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 4 && active(ev[i], seq)) {
            fired[i] = 1;
            out.nd_idx = (int)i;
        }
    }
    if (out.nd_idx >= 0) out.nd_val = ev[out.nd_idx].at("value").i64_or(0);
    int chosen = -1;
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) != 2 || ev[i].at("value").i64_or(0) == 0) continue;
        if (!active(ev[i], seq)) continue;
        if (!count_allows(fired[i], ev[i].at("count").i64_or(0))) continue;
        i64 pct = ev[i].at("pct").i64_or(0);
        if (pct > 0 && !pct_fires(pct, seed, (u64)seq)) continue;
        if (is_stdio(nr, fd)) continue;
        if (!op_matches(ev[i].at("ops").i64_or(0), nr)) continue;
        if (ev[i].at("path_ok").i64_or(0) == 0) continue;
        fired[i]++;
        chosen = (int)i;
        out.disk_idx = (int)i;
        out.disk_val = ev[i].at("value").i64_or(0);
        break;
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 6 && active(ev[i], seq) && ev[i].at("actor").i64_or(0) == 0 &&
            ev[i].at("until").i64_or(0) != 0) {
            out.pp_idx = (int)i;
            out.pp_val = ev[i].at("until").i64_or(0);
            break;
        }
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) != 5 || !active(ev[i], seq)) continue;
        if (!count_allows(fired[i], ev[i].at("count").i64_or(0))) continue;
        if (ev[i].at("actor").i64_or(0) != 0) continue;
        out.pk_idx = (int)i;
        i64 sig = ev[i].at("signal").i64_or(0);
        out.pk_sig = sig ? sig : 9;
        break;
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 7 && active(ev[i], seq)) { out.sched = (int)i; break; }
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 8 && active(ev[i], seq)) { out.effect = (int)i; break; }
    }
    return out;
}

bool glob_match(const std::string& pat, const std::string& s) {
    size_t i = 0, j = 0;
    long star = -1, match = 0;
    while (j < s.size()) {
        if (i < pat.size() && pat[i] == '?') { i++; j++; }
        else if (i < pat.size() && pat[i] == '*') { star = (long)i; match = (long)j; i++; }
        else if (i < pat.size() && pat[i] == s[j]) { i++; j++; }
        else if (star != -1) { i = (size_t)star + 1; match++; j = (size_t)match; }
        else return false;
    }
    while (i < pat.size() && pat[i] == '*') i++;
    return i == pat.size();
}

u64 compose_mask(const std::vector<Json>& ev0, i64 seq, u64 seed) {
    std::vector<Json> ev = ev0;
    std::vector<int> fired(ev.size(), 0);
    for (size_t i = 0; i < ev.size(); i++) fired[i] = (int)ev[i].at("fired").i64_or(0);
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 1 && !fired[i] && active(ev[i], seq)) { fired[i] = 1; break; }
    }
    for (int k : {3, 4}) {
        for (size_t i = 0; i < ev.size(); i++) {
            if (ev[i].at("kind").i64_or(0) == k && active(ev[i], seq)) fired[i] = 1;
        }
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) != 2 || ev[i].at("value").i64_or(0) == 0) continue;
        if (!active(ev[i], seq) || !count_allows(fired[i], ev[i].at("count").i64_or(0))) continue;
        i64 pct = ev[i].at("pct").i64_or(0);
        if (pct > 0 && !pct_fires(pct, seed, (u64)seq)) continue;
        if (is_stdio(1, 4) || !op_matches(ev[i].at("ops").i64_or(0), 1)) continue;
        if (ev[i].at("path_ok").i64_or(0) == 0) continue;
        fired[i]++;
        break;
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) == 6 && active(ev[i], seq) && ev[i].at("actor").i64_or(0) == 0 &&
            ev[i].at("until").i64_or(0) != 0) {
            fired[i] = 1;
            break;
        }
    }
    for (size_t i = 0; i < ev.size(); i++) {
        if (ev[i].at("kind").i64_or(0) != 5 || !active(ev[i], seq)) continue;
        if (!count_allows(fired[i], ev[i].at("count").i64_or(0))) continue;
        if (ev[i].at("actor").i64_or(0) != 0) continue;
        fired[i]++;
        break;
    }
    u64 mask = 0;
    for (size_t i = 0; i < ev.size(); i++)
        if (fired[i]) mask |= 1ULL << i;
    return mask;
}

}  // namespace

int main() {
    std::string root = root_dir();
    std::string ftlc = std::getenv("FTLC") ? std::getenv("FTLC") : "ftlc";
    Rng rnd(20270101);
    struct Case {
        i64 seq;
        u64 seed;
        std::vector<Json> ev;
    };
    std::vector<Case> cases;
    for (int c = 0; c < 800; c++) {
        Case k;
        k.seq = (i64)rnd.below(8);
        k.seed = 1 + rnd.below(999);
        int n = (int)rnd.below(12);
        for (int j = 0; j < n; j++) {
            Json e = Json::object();
            e.set("kind", Json::integer(1 + (i64)rnd.below(8)));
            e.set("at", Json::integer((i64)rnd.below(5)));
            e.set("until", Json::integer(rnd.below(2) == 0 ? 0 : 1 + (i64)rnd.below(8)));
            long long cnts[] = {0, 0, 1, 2};
            e.set("count", Json::integer(cnts[rnd.below(4)]));
            long long pcts[] = {0, 0, 20, 50, 99};
            e.set("pct", Json::integer(pcts[rnd.below(5)]));
            e.set("fired", Json::integer(0));
            long long ops[] = {0, 1, 2, 4, 8, 5, 15};
            e.set("ops", Json::integer(ops[rnd.below(7)]));
            long long vals[] = {0, 1, 5, 7, 9};
            e.set("value", Json::integer(vals[rnd.below(5)]));
            long long actors[] = {0, 0, 1, 2};
            e.set("actor", Json::integer(actors[rnd.below(4)]));
            long long sigs[] = {0, 9, 15};
            e.set("signal", Json::integer(sigs[rnd.below(3)]));
            long long pok[] = {0, 1, 1};
            e.set("path_ok", Json::integer(pok[rnd.below(3)]));
            k.ev.push_back(e);
        }
        cases.push_back(k);
    }
    std::vector<std::pair<std::string, std::string>> globs;
    std::string alphabet = "ab/*?";
    for (int i = 0; i < 500; i++) {
        std::string pat, str_;
        int lp = 1 + (int)rnd.below(7), ls = 1 + (int)rnd.below(7);
        for (int j = 0; j < lp; j++) pat.push_back(alphabet[rnd.below(alphabet.size())]);
        for (int j = 0; j < ls; j++) str_.push_back("ab/"[rnd.below(3)]);
        globs.push_back({pat, str_});
    }
    std::vector<std::string> inp;
    inp.push_back(std::to_string(cases.size()));
    for (auto& c : cases) {
        inp.push_back(std::to_string(c.seq) + " " + std::to_string(c.seed) + " " +
                      std::to_string(c.ev.size()));
        for (auto& e : c.ev) {
            inp.push_back(std::to_string(e.at("kind").i64_or(0)) + " " + std::to_string(e.at("at").i64_or(0)) +
                          " " + std::to_string(e.at("until").i64_or(0)) + " " +
                          std::to_string(e.at("count").i64_or(0)) + " " +
                          std::to_string(e.at("pct").i64_or(0)) + " " +
                          std::to_string(e.at("fired").i64_or(0)) + " " +
                          std::to_string(e.at("ops").i64_or(0)) + " " +
                          std::to_string(e.at("value").i64_or(0)) + " " +
                          std::to_string(e.at("actor").i64_or(0)) + " " +
                          std::to_string(e.at("signal").i64_or(0)) + " " +
                          std::to_string(e.at("path_ok").i64_or(0)));
        }
    }
    inp.push_back(std::to_string(globs.size()));
    for (auto& g : globs) inp.push_back(g.first + " " + g.second);
    std::string cbin = "/tmp/wb-ptrace-state-diff";
    std::string out;
    if (run_capture({ftlc, "-o", cbin, root + "/formal/diff/ptrace_state_selftest.c"}, out) != 0) {
        std::printf("selftest build failed:\n%s\n", out.c_str());
        return 1;
    }
    if (run_capture({cbin}, out, "", inp) != 0) {
        std::printf("selftest run failed:\n%s\n", out.c_str());
        return 1;
    }
    auto got = split_lines(out);
    int ok = 0;
    for (size_t i = 0; i < cases.size(); i++) {
        auto sel = select_events(cases[i].ev, cases[i].seq, cases[i].seed);
        u64 mask = compose_mask(cases[i].ev, cases[i].seq, cases[i].seed);
        char w[512];
        std::snprintf(w, sizeof w, "%zu %d %lld %d %lld %d %lld %d %lld %d %lld %d %lld %llu %d %d",
                      i, sel.clock_idx, (long long)sel.clock_val, sel.nl_idx, (long long)sel.nl_val,
                      sel.nd_idx, (long long)sel.nd_val, sel.disk_idx, (long long)sel.disk_val,
                      sel.pp_idx, (long long)sel.pp_val, sel.pk_idx, (long long)sel.pk_sig,
                      (unsigned long long)mask, sel.sched, sel.effect);
        if (got[i] != w) {
            std::printf("MISMATCH %zu\nwant %s\ngot  %s\n", i, w, got[i].c_str());
            return 1;
        }
        ok++;
    }
    int gok = 0;
    size_t base_line = cases.size();
    for (size_t gi = 0; gi < globs.size(); gi++) {
        char want[128];
        std::snprintf(want, sizeof want, "G %zu %d", gi, glob_match(globs[gi].first, globs[gi].second) ? 1 : 0);
        if (got[base_line + gi] != want) {
            std::printf("GLOB MISMATCH %zu '%s' '%s'\nwant %s\ngot  %s\n", gi, globs[gi].first.c_str(),
                        globs[gi].second.c_str(), want, got[base_line + gi].c_str());
            return 1;
        }
        gok++;
    }
    std::printf("ptrace_state_diff: OK (%d/%zu generated cases, %d/%zu globs)\n", ok, cases.size(), gok,
                globs.size());
    return 0;
}

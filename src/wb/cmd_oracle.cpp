// cmd_oracle.cpp — `wb oracle` (fault plan + invariant oracle) and `wb scan`.
#include "commands.hpp"
#include "effect_handle.hpp"
#include "effect_seed.hpp"
#include "paths.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <vector>
#include <unistd.h>

namespace wb {

static std::vector<std::string> inv_kinds_from_output(const std::string& out) {
    std::vector<std::string> kinds;
    for (const auto& l : split_lines(out)) {
        if (starts_with(l, "INVARIANT ")) {
            auto toks = split_ws(l);
            if (toks.size() >= 2) kinds.push_back(toks[1]);
        }
    }
    return kinds;
}

static std::string invstat_line(const std::string& out) {
    for (const auto& l : split_lines(out)) {
        if (starts_with(l, "INVSTAT")) return l;
    }
    return "";
}

int cmd_oracle(std::vector<std::string> args) {
    if (!is_executable(tracesample_bin())) {
        fprintf(stderr, "world-balance: missing tracesample (run `wb build`)\n");
        return 2;
    }
    std::string bin, ops, seedfile, expect, forbid, trace_dir, invfile, args_s;
    long long seed_n = 1;
    long long expect_exit = -999999, forbid_exit = -999999;
    std::vector<std::string> expect_output, forbid_output, extra_args;
    bool print_output = false;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        std::string v;
        if (ap.take_value("--bin", v)) bin = v;
        else if (ap.take_value("--ops", v)) ops = v;
        else if (ap.take_value("--seedfile", v)) seedfile = v;
        else if (ap.take_value("--seed", v)) seed_n = seed_num(v);
        else if (ap.take_value("--expect", v)) expect = v;
        else if (ap.take_value("--forbid", v)) forbid = v;
        else if (ap.take_value("--trace-dir", v)) trace_dir = v;
        else if (ap.take_value("--expect-exit", v)) expect_exit = seed_num(v);
        else if (ap.take_value("--forbid-exit", v)) forbid_exit = seed_num(v);
        else if (ap.take_value("--expect-output", v)) expect_output.push_back(v);
        else if (ap.take_value("--forbid-output", v)) forbid_output.push_back(v);
        else if (ap.take_value("--invariants", v)) invfile = v;
        else if (ap.take_value("--args", v)) args_s = v;
        else if (ap.take_flag("--print-output")) print_output = true;
        else ap.next();
    }
    /* --invariants FILE: custom invariant config, one rule per line
     *   expect-exit N | forbid-exit N | expect-output TEXT | forbid-output TEXT
     * (# comments and blank lines ignored). Works for binaries that do not link
     * oracle/src/inv.cpp, as well as for INVTAT-linked workloads. */
    if (!invfile.empty()) {
        std::string text;
        if (!read_file(abspath(invfile), text)) {
            fprintf(stderr, "world-balance: cannot read invariants file %s\n", invfile.c_str());
            return 2;
        }
        for (const auto& raw : split_lines(text)) {
            std::string ln = trim(raw);
            if (ln.empty() || ln[0] == '#') continue;
            auto sp = ln.find_first_of(" \t");
            std::string key = sp == std::string::npos ? ln : ln.substr(0, sp);
            std::string val = sp == std::string::npos ? "" : trim(ln.substr(sp + 1));
            if (key == "expect-exit") expect_exit = seed_num(val);
            else if (key == "forbid-exit") forbid_exit = seed_num(val);
            else if (key == "expect-output") expect_output.push_back(val);
            else if (key == "forbid-output") forbid_output.push_back(val);
            else fprintf(stderr, "world-balance: unknown rule in %s: %s\n", invfile.c_str(), ln.c_str());
        }
    }
    bool has_light = (expect_exit != -999999 || forbid_exit != -999999 ||
                      !expect_output.empty() || !forbid_output.empty());
    std::string binp = abspath(bin.empty() ? join_path(oracle_dir(), "bin/kvd2i_m0") : bin);
    std::string opsp = abspath(ops.empty() ? join_path(oracle_dir(), "seeds/ops.seed") : ops);
    if (!path_exists(binp)) {
        fprintf(stderr, "world-balance: missing %s (run `wb build`)\n", binp.c_str());
        return 2;
    }
    std::string outdir =
        trace_dir.empty() ? abspath(".wb/oracle") : abspath(trace_dir);
    make_dirs(outdir);
    std::string sf;
    Seed seedobj;
    if (!seedfile.empty()) {
        sf = abspath(seedfile);
        seedobj = Seed::load(sf);
        if (!seedobj.ok) {
            fprintf(stderr, "world-balance: %s: %s\n", sf.c_str(), seedobj.error.c_str());
            return 2;
        }
    } else {
        sf = join_path(outdir, "seed.seed");
        seedobj.seed = seed_n;
        seedobj.save(sf);
    }
    EffectHandle oracle_effects = EffectHandle::create(seed_effect_table(seedobj));
    oracle_effects = EffectHandle::suspend(std::move(oracle_effects));
    (void)oracle_effects.next_index();
    if (!args_s.empty()) extra_args = split_ws(args_s);
    std::string tr = join_path(outdir, "oracle.trace");
    std::vector<std::string> argv = {tracesample_bin(), "--trace", tr, "--seedfile", sf,
                                     "--quiet", "--", binp};
    /* the seed/ops argument is appended by default (kvd2i/logq contract); with
       --args given and no explicit --ops, only your args are appended */
    if (!ops.empty() || extra_args.empty()) argv.push_back(opsp);
    for (const auto& a : extra_args) argv.push_back(a);
    std::string run_cwd = mkdtemp_str(join_path(outdir, "cwd-"));
    if (run_cwd.empty()) {
        fprintf(stderr, "world-balance: cannot create fresh oracle cwd under %s\n", outdir.c_str());
        return 2;
    }
    std::string out;
    int rc = run_capture(argv, out, run_cwd);
    auto invs = inv_kinds_from_output(out);
    std::string stat = invstat_line(out);
    std::string bin_disp = starts_with(binp, root_dir())
                               ? binp.substr(root_dir().size() + 1)
                               : binp;
    printf("bin    %s\n", bin_disp.c_str());
    printf("seed   %lld  plan=%s\n", seedobj.seed, seedobj.hash().c_str());
    printf("exit   %d\n", rc);
    if (stat.empty() && invs.empty() && !has_light) {
        printf("ERROR  no oracle output (INVARIANT/INVSTAT) — is the binary built with oracle/src/inv.cpp?\n");
        printf("       for a binary without oracle hooks use the lightweight assertions:\n");
        printf("       wb oracle --bin BIN --expect-exit 0 --expect-output 'substring' ...\n");
        if (print_output) printf("%s", out.c_str());
        return 2;
    }
    if (has_light) {
        std::vector<std::string> fails;
        if (expect_exit != -999999 && rc != (int)expect_exit)
            fails.push_back("exit=" + std::to_string(rc) + " (expected " + std::to_string(expect_exit) + ")");
        if (forbid_exit != -999999 && rc == (int)forbid_exit)
            fails.push_back("exit=" + std::to_string(rc) + " (forbidden)");
        for (const auto& t : expect_output)
            if (out.find(t) == std::string::npos) fails.push_back("missing output: " + t);
        for (const auto& t : forbid_output)
            if (out.find(t) != std::string::npos) fails.push_back("forbidden output: " + t);
        if (!fails.empty()) {
            printf("RESULT: FAIL — ");
            for (size_t i = 0; i < fails.size(); i++) printf("%s%s", i ? "; " : "", fails[i].c_str());
            printf("\n");
            if (print_output) printf("%s", out.c_str());
            return 3;
        }
        if (stat.empty() && invs.empty()) {
            printf("RESULT: PASS — lightweight assertions ok (exit=%d)\n", rc);
            if (print_output) printf("%s", out.c_str());
            return 0;
        }
    }
    if (!stat.empty()) printf("%s\n", stat.c_str());
    std::map<std::string, int> counts;
    for (auto& k : invs) counts[k]++;
    if (counts.empty()) {
        printf("fires  none\n");
    } else {
        printf("fires ");
        bool first = true;
        for (auto& kv : counts) {
            printf("%s%s=%d", first ? "" : " ", kv.first.c_str(), kv.second);
            first = false;
        }
        printf("\n");
    }
    auto split_set = [](const std::string& s) {
        std::set<std::string> r;
        std::string cur;
        for (char c : s) {
            if (c == ',') {
                std::string t = trim(cur);
                if (!t.empty()) r.insert(t);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        std::string t = trim(cur);
        if (!t.empty()) r.insert(t);
        return r;
    };
    std::set<std::string> fired(invs.begin(), invs.end());
    if (!expect.empty()) {
        auto want = split_set(expect);
        std::string missing;
        for (auto& k : want) {
            if (!fired.count(k)) {
                if (!missing.empty()) missing += ", ";
                missing += k;
            }
        }
        if (!missing.empty()) {
            printf("RESULT: FAIL — expected invariant(s) did not fire: %s\n", missing.c_str());
            return 3;
        }
        std::string had;
        for (auto& k : want) {
            if (!had.empty()) had += ", ";
            had += k;
        }
        printf("RESULT: PASS — expected invariant(s) fired: %s\n", had.c_str());
        return 0;
    }
    if (!forbid.empty()) {
        auto badset = split_set(forbid);
        std::string bad;
        for (auto& k : badset) {
            if (fired.count(k)) {
                if (!bad.empty()) bad += ", ";
                bad += k;
            }
        }
        if (!bad.empty()) {
            printf("RESULT: FAIL — forbidden invariant(s) fired: %s\n", bad.c_str());
            return 3;
        }
        printf("RESULT: PASS — no forbidden invariant fired\n");
        return 0;
    }
    if (print_output) printf("%s", out.c_str());
    return 0;
}

// ---------------- wb scan ----------------
struct ScanTally {
    std::map<std::string, long long> hits, fires, checks;
};

static void parse_invstat(const std::string& out, ScanTally& t) {
    static const std::vector<std::string> kinds = {"atomicity", "durability",
                                                    "recovery_consistency", "monotonicity",
                                                    "idempotence"};
    std::string line = invstat_line(out);
    if (line.empty()) return;
    // "INVSTAT checks k=v ... fires k=v ..."
    size_t ci = line.find("checks");
    size_t fi = line.find("fires");
    if (ci == std::string::npos || fi == std::string::npos) return;
    auto parse_part = [&](const std::string& part, std::map<std::string, long long>& dst) {
        auto toks = split_ws(part);
        for (auto& tk : toks) {
            size_t eq = tk.find('=');
            if (eq == std::string::npos) continue;
            dst[tk.substr(0, eq)] += seed_num(tk.substr(eq + 1));
        }
    };
    parse_part(line.substr(ci + 6, fi - (ci + 6)), t.checks);
    parse_part(line.substr(fi + 5), t.fires);
    (void)kinds;
}

int cmd_scan(std::vector<std::string> args) {
    if (!is_executable(tracesample_bin())) {
        fprintf(stderr, "world-balance: missing tracesample (run `wb build`)\n");
        return 2;
    }
    std::string bin, ops, outp;
    long long n = 150, rng_seed = 7;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        std::string v;
        if (ap.take_value("--bin", v)) bin = v;
        else if (ap.take_value("--ops", v)) ops = v;
        else if (ap.take_value("--n", v)) n = seed_num(v);
        else if (ap.take_value("--rng", v)) rng_seed = seed_num(v);
        else if (ap.take_value("--out", v)) outp = v;
        else ap.next();
    }
    if (bin.empty()) {
        fprintf(stderr, "usage: wb scan --bin BIN [--ops FILE] [--n N] [--rng N] [--out FILE]\n");
        return 2;
    }
    std::string binp = abspath(bin);
    std::string opsp = abspath(ops.empty() ? join_path(oracle_dir(), "seeds/ops.seed") : ops);
    static const std::vector<std::string> kinds = {"atomicity", "durability",
                                                    "recovery_consistency", "monotonicity",
                                                    "idempotence"};
    static const std::vector<std::string> ERR = {"", "EIO", "ENOSPC", "EACCES", "EPERM", "ENXIO",
                                                 "EINTR", "EBUSY", "EROFS", "ENOMEM", "EFBIG"};
    std::mt19937_64 rng((uint64_t)rng_seed);
    std::map<std::string, long long> hits, fires, checks;
    std::string tracep = "/tmp/wb-scan-" + std::to_string((long long)getpid()) + ".trace";
    for (long long it = 0; it < n; it++) {
        unsigned char plan[16];
        for (int i = 0; i < 16; i++) plan[i] = (unsigned char)(rng() % 256);
        plan[1] = (unsigned char)(1 + rng() % 25);
        plan[7] = (unsigned char)(1 + rng() % 25);
        int ei = plan[0] % 11;
        int dat = plan[1];
        int om = (plan[2] & 15) ? (plan[2] & 15) : 15;
        int jm = plan[3] * 4;
        int ja = plan[4];
        int loss = plan[5] % 101;
        int delay = plan[6] / 16;
        int fa = plan[7] ? plan[7] : 1;
        unsigned long long sd = 0;
        for (int i = 0; i < 8; i++) sd |= ((unsigned long long)plan[8 + i]) << (8 * i);
        if (!sd) sd = 1;
        std::vector<std::string> argv = {tracesample_bin(), "--trace", tracep, "--seed",
                                         std::to_string(sd), "--fault-at", std::to_string(fa)};
        if (ei) {
            argv.push_back("--disk-errno");
            argv.push_back(ERR[(size_t)ei] + "@" + std::to_string(dat ? dat : fa) + "," +
                           std::to_string(om));
        }
        if (jm && ja) {
            argv.push_back("--clock-jump");
            argv.push_back(std::to_string(jm) + "@" + std::to_string(ja));
        }
        if (loss) {
            argv.push_back("--net-loss");
            argv.push_back(std::to_string(loss));
        }
        if (delay) {
            argv.push_back("--net-delay");
            argv.push_back(std::to_string(delay));
        }
        argv.push_back("--");
        argv.push_back(binp);
        argv.push_back(opsp);
        std::string out;
        run_capture(argv, out);
        auto invs = inv_kinds_from_output(out);
        std::set<std::string> uniq(invs.begin(), invs.end());
        for (auto& k : uniq) hits[k]++;
        ScanTally t;
        parse_invstat(out, t);
        for (auto& kv : t.checks) checks[kv.first] += kv.second;
        for (auto& kv : t.fires) fires[kv.first] += kv.second;
    }
    std::ostringstream js;
    js << "{\n  \"bin\": \"" << json_escape(binp) << "\",\n";
    js << "  \"ops\": \"" << json_escape(opsp) << "\",\n";
    js << "  \"plans\": " << n << ",\n";
    auto emit_map = [&](const char* name, const std::map<std::string, long long>& m, bool last) {
        js << "  \"" << name << "\": {";
        for (size_t i = 0; i < kinds.size(); i++) {
            if (i) js << ", ";
            long long v = 0;
            auto it = m.find(kinds[i]);
            if (it != m.end()) v = it->second;
            js << "\"" << kinds[i] << "\": " << v;
        }
        js << "}" << (last ? "\n" : ",\n");
    };
    emit_map("plans_hit", hits, false);
    emit_map("total_fires", fires, false);
    emit_map("total_checks", checks, true);
    js << "}\n";
    std::string s = js.str();
    printf("%s", s.c_str());
    if (!outp.empty()) write_file(outp, s);
    return 0;
}

}  // namespace wb

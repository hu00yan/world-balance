// cmd_covloop.cpp — coverage-guided seed exploration loop (C++ port of covplan).
#include "commands.hpp"
#include "paths.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <vector>

namespace wb {

struct RunResult {
    std::set<int> cov;
    std::string bh = "none";
    int viol = 0;
    std::vector<std::string> invs;
};

struct Runner {
    std::string workdir;
    std::string tracesample;
    std::string target;
    std::string ops;
    int calls = 0;

    RunResult run(const Seed& seed) {
        calls++;
        std::string seedpath = join_path(workdir, "plan.seed");
        std::string tracepath = join_path(workdir, "tr.trace");
        seed.save(seedpath);
        std::vector<std::string> argv = {tracesample, "--trace", tracepath,
                                         "--seedfile", seedpath, "--", target, ops};
        std::string out;
        int rc = run_capture(argv, out, workdir);
        RunResult r;
        if (rc == 127) {
            fprintf(stderr,
                    "world-balance: cannot run %s (run `wb build` first)\n", tracesample.c_str());
            exit(2);
        }
        for (const auto& line : split_lines(out)) {
            if (starts_with(line, "COV ")) {
                std::string rest = line.substr(4);
                std::string cur;
                for (size_t i = 0; i <= rest.size(); i++) {
                    if (i == rest.size() || rest[i] == ',') {
                        if (!cur.empty()) {
                            size_t c = cur.find(':');
                            if (c != std::string::npos) {
                                int id = (int)seed_num(cur.substr(0, c));
                                std::string v = cur.substr(c + 1);
                                if (v != "0") r.cov.insert(id);
                            }
                        }
                        cur.clear();
                    } else {
                        cur.push_back(rest[i]);
                    }
                }
            } else if (starts_with(line, "RESULT ")) {
                size_t p = line.find("hash=");
                if (p != std::string::npos) r.bh = line.substr(p + 5, 16);
                size_t v = line.find("violations=");
                if (v != std::string::npos) r.viol = (int)seed_num(line.substr(v + 11));
            } else if (starts_with(line, "INVARIANT ")) {
                auto toks = split_ws(line);
                if (toks.size() >= 2) r.invs.push_back(toks[1]);
            }
        }
        return r;
    }
};

static long long ri(std::mt19937_64& rng, long long n) {
    return (long long)(rng() % (uint64_t)n);
}

struct ArmResult {
    std::string arm;
    long long rng_seed = 0;
    long long iters = 0;
    long long final_cov = 0;
    long long corpus = 0;
    long long behaviors = 0;
    long long calls = 0;
    bool has_viol = false;
    long long viol_it = 0;
    std::string viol_hash;
    std::string viol_seed;
};

static ArmResult run_arm(Runner& runner, const std::string& arm, long long rng_seed,
                         long long iters, const Seed& init_seed, const std::string& seed_dir) {
    std::mt19937_64 rng((uint64_t)rng_seed);
    std::vector<Seed> corpus = {init_seed};
    std::set<int> seen_cov;
    std::set<std::string> seen_bh;
    ArmResult res;
    res.arm = arm;
    res.rng_seed = rng_seed;
    res.iters = iters;

    RunResult r0 = runner.run(init_seed);
    for (int id : r0.cov) seen_cov.insert(id);
    seen_bh.insert(r0.bh);
    if (r0.viol && !res.has_viol) {
        res.has_viol = true;
        res.viol_it = 0;
        res.viol_seed = init_seed.dumps();
        res.viol_hash = init_seed.hash();
        init_seed.save(join_path(seed_dir, "viol_" + arm + "_rep" + std::to_string(rng_seed) + ".seed"));
    }
    for (long long it = 1; it <= iters; it++) {
        Seed base = (arm != "blind") ? corpus[(size_t)ri(rng, (long long)corpus.size())] : init_seed;
        Seed cand = mutate(rng, base);
        RunResult r = runner.run(cand);
        std::vector<int> new_cov;
        for (int id : r.cov)
            if (!seen_cov.count(id)) new_cov.push_back(id);
        bool bh_new = !seen_bh.count(r.bh);
        bool accept = false;
        if (arm == "cov") accept = !new_cov.empty();
        else if (arm == "covbh") accept = !new_cov.empty() || bh_new;
        if (accept) corpus.push_back(cand);
        for (int id : r.cov) seen_cov.insert(id);
        seen_bh.insert(r.bh);
        if (r.viol && !res.has_viol) {
            res.has_viol = true;
            res.viol_it = it;
            res.viol_seed = cand.dumps();
            res.viol_hash = cand.hash();
            cand.save(join_path(seed_dir, "viol_" + arm + "_rep" + std::to_string(rng_seed) + ".seed"));
        }
    }
    res.final_cov = (long long)seen_cov.size();
    res.corpus = (long long)corpus.size();
    res.behaviors = (long long)seen_bh.size();
    res.calls = runner.calls;
    return res;
}

static std::vector<std::string> split_commas(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == ',') {
            std::string t = trim(cur);
            if (!t.empty()) out.push_back(t);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    std::string t = trim(cur);
    if (!t.empty()) out.push_back(t);
    return out;
}

int cmd_covloop(std::vector<std::string> args) {
    long long iters = 300, reps = 1;
    std::string arms_s = "covbh,blind";
    std::string out = join_path(covloop_dir(), "results_seed.json");
    std::string workdir = join_path(covloop_dir(), "run_plan");
    std::string init_seedfile, target, ops, tracesample;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        std::string v;
        if (ap.take_value("--iters", v)) iters = seed_num(v);
        else if (ap.take_value("--reps", v)) reps = seed_num(v);
        else if (ap.take_value("--arms", v)) arms_s = v;
        else if (ap.take_value("--out", v)) out = v;
        else if (ap.take_value("--workdir", v)) workdir = v;
        else if (ap.take_value("--init-seedfile", v)) init_seedfile = v;
        else if (ap.take_value("--target", v)) target = v;
        else if (ap.take_value("--ops", v)) ops = v;
        else if (ap.take_value("--tracesample", v)) tracesample = v;
        else if (ap.take_value("--timeout", v)) (void)v;
        else ap.next();
    }
    Runner runner;
    runner.workdir = abspath(workdir);
    runner.tracesample = abspath(tracesample.empty() ? tracesample_bin() : tracesample);
    runner.target = abspath(target.empty() ? join_path(covloop_dir(), "bin/kvd3") : target);
    runner.ops = abspath(ops.empty() ? join_path(covloop_dir(), "seeds/ops.seed") : ops);
    if (!is_executable(runner.tracesample) || !is_executable(runner.target)) {
        fprintf(stderr, "world-balance: missing %s / %s (run `wb build`)\n",
                runner.tracesample.c_str(), runner.target.c_str());
        return 2;
    }
    make_dirs(runner.workdir);
    std::string seed_dir = join_path(runner.workdir, "seeds");
    make_dirs(seed_dir);
    Seed init;
    if (!init_seedfile.empty()) {
        init = Seed::load(abspath(init_seedfile));
        if (!init.ok) {
            fprintf(stderr, "world-balance: %s: %s\n", init_seedfile.c_str(), init.error.c_str());
            return 2;
        }
    } else {
        init.seed = 0x0101010101010101LL;
        init.events.clear();
    }
    init.save(join_path(seed_dir, "init.seed"));

    RunResult a = runner.run(init);
    RunResult b = runner.run(init);
    if (a.cov != b.cov || a.bh != b.bh || a.viol != b.viol) {
        fprintf(stderr, "non-deterministic run on same seed\n");
        return 1;
    }
    fprintf(stderr,
            "[seed] init hash=%s: %zu cov ids, bh=%s, violations=%d; deterministic rerun OK\n",
            init.hash().c_str(), a.cov.size(), a.bh.c_str(), a.viol);
    if (a.cov.empty()) {
        fprintf(stderr,
                "world-balance: covloop: target printed no `COV id:count,...` line (cov=0) — "
                "refusing to report a success with nothing measured.\n"
                "  covloop needs the target to print COV sites and a `RESULT hash=<16hex> ...` line\n"
                "  (see covloop/workload/kvd3.cpp for the contract). For binaries without COV hooks\n"
                "  use the lightweight oracle instead: wb oracle --bin BIN --expect-exit 0\n"
                "  [--expect-output TEXT] ...\n");
        return 3;
    }

    auto arms = split_commas(arms_s);
    std::vector<ArmResult> results;
    for (long long rep = 0; rep < reps; rep++) {
        for (const auto& arm : arms) {
            ArmResult r = run_arm(runner, arm, 2000 + rep, iters, init, seed_dir);
            fprintf(stderr, "[seed] rep=%lld arm=%-6s cov=%3lld corpus=%3lld behaviors=%4lld viol=%s\n",
                    rep, arm.c_str(), r.final_cov, r.corpus, r.behaviors,
                    r.has_viol ? ("yes@" + std::to_string(r.viol_it)).c_str() : "no");
            results.push_back(r);
        }
    }

    std::ostringstream js;
    js << "{\n  \"format\": \"detsim-seed v1\",\n";
    js << "  \"init_hash\": \"" << init.hash() << "\",\n";
    js << "  \"init_seed\": \"" << json_escape(init.dumps()) << "\",\n";
    js << "  \"init_cov\": " << a.cov.size() << ",\n";
    js << "  \"iters\": " << iters << ",\n  \"reps\": " << reps << ",\n  \"results\": [\n";
    for (size_t i = 0; i < results.size(); i++) {
        auto& r = results[i];
        js << "    {\"arm\": \"" << r.arm << "\", \"rng_seed\": " << r.rng_seed
           << ", \"iters\": " << r.iters << ", \"final_cov\": " << r.final_cov
           << ", \"corpus\": " << r.corpus << ", \"behaviors\": " << r.behaviors
           << ", \"calls\": " << r.calls << ", \"viol_seed\": ";
        if (r.has_viol) {
            js << "{\"it\": " << r.viol_it << ", \"hash\": \"" << r.viol_hash
               << "\", \"seed\": \"" << json_escape(r.viol_seed) << "\"}";
        } else {
            js << "null";
        }
        js << "}" << (i + 1 < results.size() ? "," : "") << "\n";
    }
    js << "  ]\n}\n";
    make_dirs(dir_name(abspath(out)));
    write_file(out, js.str());
    fprintf(stderr, "wrote %s\n", out.c_str());
    return 0;
}

}  // namespace wb

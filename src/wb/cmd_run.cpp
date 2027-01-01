// cmd_run.cpp — `wb run` (same-seed trace comparison) and `wb diff`.
#include "commands.hpp"
#include "effect_handle.hpp"
#include "effect_seed.hpp"
#include "paths.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <cstdio>
#include <cstdlib>
#include <vector>

namespace wb {

static bool check_bins(const std::vector<std::string>& bins) {
    std::string missing;
    for (auto& b : bins) {
        if (!is_executable(b)) {
            if (!missing.empty()) missing += ", ";
            missing += b;
        }
    }
    if (!missing.empty()) {
        fprintf(stderr,
                "world-balance: missing %s\n  run: %s build\n", missing.c_str(),
                join_path(root_dir(), "wb").c_str());
        return false;
    }
    return true;
}

static void read_trace_meta(const std::string& path, long long& events, std::string& hash_line) {
    events = 0;
    hash_line.clear();
    std::string text;
    if (!read_file(path, text)) return;
    for (const auto& raw : split_lines(text)) {
        if (raw.empty()) continue;
        if (raw[0] == '#') {
            if (starts_with(raw, "# hash=")) hash_line = raw.substr(2);
        } else {
            events++;
        }
    }
}

int cmd_run(std::vector<std::string> args) {
    if (!check_bins({tracesample_bin(), tracediff_bin()})) return 2;
    std::vector<std::string> pre, cmd;
    bool sep = false;
    for (const auto& a : args) {
        if (!sep && a == "--") {
            sep = true;
            continue;
        }
        if (sep)
            cmd.push_back(a);
        else
            pre.push_back(a);
    }
    long long seed_n = 1, repeat = 2, timeout_s = 120;
    long long expect_exit = 0;
    bool have_expect_exit = false;
    std::string seedfile, trace_dir, cwd_opt, name;
    bool sched = false;
    bool fresh_cwd = false;
    ArgParser ap;
    ap.args = pre;
    while (ap.has()) {
        std::string v;
        if (ap.take_flag("--fresh-cwd")) {
            fresh_cwd = true;
        } else if (ap.take_flag("--sched")) {
            sched = true;
        } else if (ap.take_value("--seed", v)) {
            seed_n = seed_num(v);
        } else if (ap.take_value("--seedfile", v)) {
            seedfile = v;
        } else if (ap.take_value("--repeat", v)) {
            repeat = seed_num(v);
        } else if (ap.take_value("--trace-dir", v)) {
            trace_dir = v;
        } else if (ap.take_value("--cwd", v)) {
            cwd_opt = v;
        } else if (ap.take_value("--name", v)) {
            name = v;
        } else if (ap.take_value("--timeout", v)) {
            timeout_s = seed_num(v);
        } else if (ap.take_value("--expect-exit", v)) {
            expect_exit = seed_num(v);
            have_expect_exit = true;
        } else {
            // first non-flag token starts the command
            cmd.insert(cmd.end(), ap.args.begin() + (long)ap.i, ap.args.end());
            break;
        }
    }
    (void)timeout_s;
    if (cmd.empty()) {
        fprintf(stderr, "world-balance: missing command after --\n");
        return 2;
    }
    if (cmd[0].find('/') != std::string::npos && cmd[0][0] != '/') {
        std::string cand = abspath(cmd[0]);
        if (path_exists(cand)) cmd[0] = cand;
    }
    Seed seed;
    std::string sf;
    if (!seedfile.empty()) {
        sf = abspath(seedfile);
        if (!path_exists(sf)) {
            fprintf(stderr, "world-balance: no such seedfile: %s\n", sf.c_str());
            return 2;
        }
        seed = Seed::load(sf);
        if (!seed.ok) {
            fprintf(stderr, "world-balance: %s: %s\n", sf.c_str(), seed.error.c_str());
            return 2;
        }
    } else {
        seed.seed = seed_n;
    }

    std::string outdir;
    if (trace_dir.empty()) {
        std::string runs = join_path(cwd_str(), ".wb/runs");
        make_dirs(runs);
        outdir = mkdtemp_str(join_path(runs, (name.empty() ? "run" : name) + "-" + timestamp() + "-"));
        if (outdir.empty()) {
            fprintf(stderr, "world-balance: cannot create run directory under %s\n", runs.c_str());
            return 2;
        }
    } else {
        outdir = abspath(trace_dir);
        make_dirs(outdir);
    }
    if (sf.empty()) {
        sf = join_path(outdir, "seed.seed");
        seed.save(sf);
    } else {
        std::string data;
        if (read_file(sf, data)) write_file(join_path(outdir, "seed.seed"), data);
    }

    std::vector<std::string> traces;
    std::vector<long long> exits;
    EffectHandle pending_effects = EffectHandle::create(seed_effect_table(seed));
    for (long long i = 1; i <= repeat; i++) {
        EffectHandle rep_effects = EffectHandle::create({});
        if (i < repeat) {
            auto split = EffectHandle::fork(std::move(pending_effects));
            rep_effects = std::move(split.first);
            pending_effects = std::move(split.second);
        } else {
            rep_effects = std::move(pending_effects);
        }
        rep_effects = EffectHandle::suspend(std::move(rep_effects));
        (void)rep_effects.next_index();
        std::string rdir;
        if (fresh_cwd) {
            std::string base = cwd_opt.empty() ? outdir : abspath(cwd_opt);
            make_dirs(base);
            rdir = mkdtemp_str(join_path(base, "cwd-rep" + std::to_string(i) + "-"));
            if (rdir.empty()) {
                fprintf(stderr, "world-balance: cannot create fresh cwd under %s\n", base.c_str());
                return 2;
            }
        } else {
            rdir = cwd_opt.empty() ? join_path(outdir, "rep" + std::to_string(i))
                                   : abspath(cwd_opt);
            make_dirs(rdir);
        }
        std::string tr = join_path(outdir, "rep" + std::to_string(i) + ".trace");
        std::vector<std::string> argv = {tracesample_bin(), "--trace", tr, "--seedfile", sf,
                                         "--quiet", "--follow"};
        if (sched) argv.push_back("--sched");   /* serial scheduler + follow (multithreaded targets) */
        argv.push_back("--");
        argv.insert(argv.end(), cmd.begin(), cmd.end());
        std::string out;
        int rc = run_capture(argv, out, rdir);
        traces.push_back(tr);
        exits.push_back(rc);
        write_file(join_path(outdir, "rep" + std::to_string(i) + ".out"), out);
        if (!path_exists(tr)) {
            fprintf(stderr, "world-balance: tracesample produced no trace (exit %d)\n%s\n", rc,
                    out.substr(0, 500).c_str());
            return 2;
        }
    }

    printf("seed   %lld  plan=%s  events=%zu\n", seed.seed, seed.hash().c_str(), seed.events.size());
    printf("outdir %s\n", outdir.c_str());
    for (size_t i = 0; i < traces.size(); i++) {
        long long ev = 0;
        std::string hl;
        read_trace_meta(traces[i], ev, hl);
        printf("rep%-3zu exit=%-3lld events=%-4lld %s\n", i + 1, exits[i], ev, hl.c_str());
    }
    bool traces_ok = true;
    for (size_t i = 1; i < traces.size(); i++) {
        std::string msg;
        int rc = run_capture({tracediff_bin(), traces[0], traces[i]}, msg);
        std::string first = split_lines(msg).empty() ? "" : trim(split_lines(msg)[0]);
        if (rc == 0) {
            printf("diff  rep1 vs rep%zu: %s\n", i + 1, first.empty() ? "MATCH" : first.c_str());
        } else {
            traces_ok = false;
            printf("diff  rep1 vs rep%zu: DIVERGED\n%s\n", i + 1, msg.c_str());
        }
    }
    bool exits_same = true;
    for (size_t i = 1; i < exits.size(); i++)
        if (exits[i] != exits[0]) exits_same = false;
    bool exit_allowed = exits_same && exits[0] == expect_exit;
    if (!traces_ok) {
        printf("RESULT: DIVERGED\n");
        if (!sched) {
            std::string t0;
            if (read_file(traces[0], t0) && t0.find("|clone|") != std::string::npos)
                printf("hint: the target creates threads (clone) — retry with --sched for the deterministic serial scheduler\n");
        }
        return 1;
    }
    if (!exit_allowed) {
        if (!exits_same) {
            printf("RESULT: FAILED — traces match but exit codes differ across repetitions\n");
        } else if (have_expect_exit) {
            printf("RESULT: FAILED — traces match but target exit=%lld (expected %lld)\n",
                   exits[0], expect_exit);
        } else {
            printf("RESULT: FAILED — traces match but target exit=%lld is non-zero (pass --expect-exit %lld to accept)\n",
                   exits[0], exits[0]);
        }
        return 1;
    }
    printf("RESULT: MATCH\n");
    return 0;
}

int cmd_diff(std::vector<std::string> args) {
    if (!check_bins({tracediff_bin()})) return 2;
    std::vector<std::string> argv = {tracediff_bin()};
    std::vector<std::string> pos;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        if (ap.take_flag("--ignore-pid")) argv.push_back("--ignore-pid");
        else if (ap.take_flag("--first")) argv.push_back("--first");
        else pos.push_back(ap.next());
    }
    if (pos.size() < 2) {
        fprintf(stderr, "usage: wb diff [--first] [--ignore-pid] A.trace B.trace\n");
        return 2;
    }
    argv.push_back(pos[0]);
    argv.push_back(pos[1]);
    return run_inherit(argv);
}

}  // namespace wb

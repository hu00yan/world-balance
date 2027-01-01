// cmd_ext.cpp — `wb multi` (multi-node lockstep) and `wb tree` (QEMU snapshot tree).
//
// The implementations live in cluster/ (Go simulator + socket/QMP lockstep) and
// qemu/tree/detsim-tree (snapshot-tree manager); these commands are the CLI entry
// points from the single wb binary.
#include "commands.hpp"
#include "paths.hpp"
#include "util.hpp"

#include <cstdio>
#include <string>
#include <vector>
#include <unistd.h>
#include <map>

namespace wb {

static bool need(const std::string& path, const char* build_hint) {
    if (path_exists(path)) return true;
    fprintf(stderr, "world-balance: missing %s — run: %s\n", path.c_str(), build_hint);
    return false;
}

static std::map<long long, std::string> node_hashes(const std::string& out) {
    std::map<long long, std::string> m;
    for (const auto& line : split_lines(out)) {
        if (!starts_with(line, "NODE_HASH")) continue;
        auto toks = split_ws(line);
        long long node = -1;
        std::string hash;
        for (size_t i = 0; i < toks.size(); i++) {
            if (starts_with(toks[i], "node=")) node = seed_num(toks[i].substr(5));
            if (starts_with(toks[i], "fnv1a=")) hash = toks[i].substr(6);
        }
        if (node >= 0 && !hash.empty()) m[node] = hash;
    }
    return m;
}

int cmd_multi(std::vector<std::string> args) {
    std::string arm = "sim";
    std::vector<std::string> pass;
    bool verify = false;
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--verify") { verify = true; continue; }
        if (args[i] == "--arm" && i + 1 < args.size()) {
            arm = args[++i];
            continue;
        }
        if (starts_with(args[i], "--arm=")) {
            arm = args[i].substr(6);
            continue;
        }
        pass.push_back(args[i]);
    }
    const std::string root = root_dir();
    if (verify) {
        const std::string bin = root + "/cluster/bin/multid";
        if (!need(bin, "make cluster-build")) return 2;
        std::string seed = "7", nodes = "2", endms = "10";
        for (size_t i = 0; i < pass.size(); i++) {
            if ((pass[i] == "--seed" || pass[i] == "-seed") && i + 1 < pass.size()) seed = pass[++i];
            else if ((pass[i] == "--nodes" || pass[i] == "-nodes") && i + 1 < pass.size()) nodes = pass[++i];
            else if ((pass[i] == "--end-ms" || pass[i] == "-end-ms") && i + 1 < pass.size()) endms = pass[++i];
        }
        std::string tag = std::to_string((long long)getpid());
        std::string sim_out, sock_out;
        int rcs = run_capture({bin, "sim", "--nodes", nodes, "--seed", seed, "--end-ms", endms,
                               "--out", "/tmp/wb-multi-sim-" + tag}, sim_out);
        int rcc = run_capture({"bash", root + "/cluster/scripts/run_lockstep.sh", seed, nodes, endms,
                               "/tmp/wb-multi-sock-" + tag}, sock_out);
        if (rcs != 0 || rcc != 0) {
            fprintf(stderr, "world-balance: wb multi --verify: sim rc=%d socket rc=%d\n", rcs, rcc);
            return 1;
        }
        auto sh = node_hashes(sim_out);
        auto so = node_hashes(sock_out);
        if (sh.empty() || sh != so) {
            fprintf(stderr, "world-balance: wb multi --verify: arms differ (sim=%zu socket=%zu)\n",
                    sh.size(), so.size());
            for (auto& kv : sh) fprintf(stderr, "  sim node=%lld fnv1a=%s\n", kv.first, kv.second.c_str());
            for (auto& kv : so) fprintf(stderr, "  sock node=%lld fnv1a=%s\n", kv.first, kv.second.c_str());
            return 1;
        }
        printf("MULTI_VERIFY nodes=%s seed=%s end_ms=%s nodes_same=%zu RESULT: PASS\n",
               nodes.c_str(), seed.c_str(), endms.c_str(), sh.size());
        return 0;
    }
    if (arm == "sim") {
        const std::string bin = root + "/cluster/bin/multid";
        if (!need(bin, "make cluster-build")) return 2;
        std::vector<std::string> argv{bin, "sim"};
        argv.insert(argv.end(), pass.begin(), pass.end());
        return run_inherit(argv);
    }
    if (arm == "socket") {
        std::string seed = "7", nodes = "2", endms = "100", out = "/tmp/wb-lockstep";
        for (size_t i = 0; i < pass.size(); i++) {
            if ((pass[i] == "--seed" || pass[i] == "-seed") && i + 1 < pass.size()) seed = pass[++i];
            else if ((pass[i] == "--nodes" || pass[i] == "-nodes") && i + 1 < pass.size()) nodes = pass[++i];
            else if ((pass[i] == "--end-ms" || pass[i] == "-end-ms") && i + 1 < pass.size()) endms = pass[++i];
            else if (pass[i] == "--out" && i + 1 < pass.size()) out = pass[++i];
        }
        return run_inherit({"bash", root + "/cluster/scripts/run_lockstep.sh", seed, nodes, endms, out});
    }
    if (arm == "verify") {
        const std::string bin = root + "/cluster/bin/multid";
        if (!need(bin, "make cluster-build")) return 2;
        std::vector<std::string> argv{"python3", root + "/cluster/scripts/verify.py"};
        argv.insert(argv.end(), pass.begin(), pass.end());
        return run_inherit(argv);
    }
    fprintf(stderr, "world-balance: wb multi: unknown --arm '%s' (sim | socket | verify)\n", arm.c_str());
    return 2;
}

int cmd_tree(std::vector<std::string> args) {
    const std::string script = root_dir() + "/qemu/tree/detsim-tree";
    if (!need(script, "git checkout qemu/tree/detsim-tree")) return 2;
    std::vector<std::string> argv{"python3", script};
    argv.insert(argv.end(), args.begin(), args.end());
    return run_inherit(argv);
}

}  // namespace wb

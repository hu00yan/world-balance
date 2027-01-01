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

namespace wb {

static bool need(const std::string& path, const char* build_hint) {
    if (path_exists(path)) return true;
    fprintf(stderr, "world-balance: missing %s — run: %s\n", path.c_str(), build_hint);
    return false;
}

int cmd_multi(std::vector<std::string> args) {
    std::string arm = "sim";
    std::vector<std::string> pass;
    for (size_t i = 0; i < args.size(); i++) {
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

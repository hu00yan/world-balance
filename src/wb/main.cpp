// main.cpp — wb CLI entry point.
#include "commands.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace wb {
void print_usage() {
    printf(
        "wb — world-balance CLI (C++23, FTLC)\n"
        "\n"
        "  wb doctor [--build] [--json]      check machine + built tools\n"
        "  wb build [--ftlc PATH]            build wb + harness + oracle + covloop (FTLC only)\n"
        "  wb seed new|show|hash|check|diff|mutate|frombytes|from-chaosmesh ...  detsim-seed v1 helpers\n"
        "  wb run [--seed N|--seedfile F] [--repeat K] [--cwd DIR] [--fresh-cwd] [--expect-exit N]\n"
        "         [--trace-dir DIR] [--sched] -- CMD...\n"
        "  wb diff [--first] [--ignore-pid] A.trace B.trace\n"
        "  wb oracle --bin BIN --ops FILE [--seedfile F] [--expect K] [--forbid K]   (fresh cwd per run)\n"
        "  wb scan --bin BIN [--ops FILE] [--n N] [--rng N] [--out FILE]\n"
        "  wb covloop [--iters N] [--reps N] [--arms covbh,blind] [--target BIN] [--ops FILE]\n"
        "  wb install --into REPO [--with-skill] [--with-ci] [--force]\n"
        "  wb multi [--arm sim|socket|verify] [--nodes N] [--seed S] [--end-ms MS]  multi-node lockstep\n"
        "  wb tree build|verify|replay|list|show|path ...   QEMU snapshot tree (qemu/tree/detsim-tree)\n");
}
}  // namespace wb

int main(int argc, char** argv) {
    if (argc < 2) {
        wb::print_usage();
        return 2;
    }
    std::string cmd = argv[1];
    std::vector<std::string> args;
    for (int i = 2; i < argc; i++) args.push_back(argv[i]);
    if (cmd == "doctor") return wb::cmd_doctor(args);
    if (cmd == "build") return wb::cmd_build(args);
    if (cmd == "seed") return wb::cmd_seed(args);
    if (cmd == "run") return wb::cmd_run(args);
    if (cmd == "diff") return wb::cmd_diff(args);
    if (cmd == "oracle") return wb::cmd_oracle(args);
    if (cmd == "covloop") return wb::cmd_covloop(args);
    if (cmd == "scan") return wb::cmd_scan(args);
    if (cmd == "install") return wb::cmd_install(args);
    if (cmd == "multi") return wb::cmd_multi(args);
    if (cmd == "tree") return wb::cmd_tree(args);
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        wb::print_usage();
        return 0;
    }
    if (cmd == "--version" || cmd == "version") {
        printf("wb (world-balance) C++23\n");
        return 0;
    }
    fprintf(stderr, "world-balance: unknown command '%s'\n", cmd.c_str());
    wb::print_usage();
    return 2;
}

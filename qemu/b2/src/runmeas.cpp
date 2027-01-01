// b2 runmeas: run an arbitrary command, report BENCH_START->BENCH_END wall time and key lines.
#include "qrunner.hpp"
#include <cstdio>

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: runmeas <cmd> [args...]\n"); return 2; }
    std::vector<std::string> cmd;
    for (int i = 1; i < argc; i++) cmd.push_back(argv[i]);
    QemuRun r = run_qemu(cmd);
    std::printf("WALL_BENCH %.4f RC %d\n", r.wall_bench, r.rc);
    for (auto& l : r.lines) {
        bool keep = false;
        for (const char* k : {"BENCH_START", "BENCH_END", "TSC ", "MONO ", "REAL ", "work="}) {
            std::string key(k);
            if (l.rfind(key, 0) == 0 || l.find(" " + key) != std::string::npos) keep = true;
        }
        if (keep) std::printf("%s\n", l.c_str());
    }
    return 0;
}

// b2 shapes_run: tiny/wide workload shapes under tcg, icount and nochain.
#include "qrunner.hpp"
#include <cstdio>

static const std::vector<std::string> BASE = {
    "qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m", "512",
    "-display", "none", "-no-reboot", "-nodefaults", "-monitor", "none",
    "-rtc", "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd", "initrd_shapes.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none", "-serial", "stdio"};

static QemuRun run(const char* shape, long long n, const std::vector<std::string>& extra) {
    std::vector<std::string> cmd = BASE;
    for (auto& e : extra) cmd.push_back(e);
    cmd.push_back("-append");
    char app[512];
    std::snprintf(app, sizeof app,
                  "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- %s %lld",
                  shape, n);
    cmd.push_back(app);
    return run_qemu(cmd);
}

int main() {
    struct V { const char* label; std::vector<std::string> extra; };
    std::vector<V> vs = {{"tcg", {}},
                         {"icount_s0", {"-icount", "shift=0,sleep=off,align=off"}},
                         {"nochain", {"-d", "nochain"}}};
    struct S { const char* shape; long long n; };
    std::vector<S> shapes = {{"tiny", 200000000LL}, {"wide", 10000000LL}};
    for (auto& s : shapes) {
        for (auto& v : vs) {
            QemuRun r = run(s.shape, s.n, v.extra);
            std::string h = first_with_prefix(r.lines, "BENCH_END");
            std::printf("%-5s %-10s wall=%.4f %s\n", s.shape, v.label, r.wall_bench, h.c_str());
        }
    }
    return 0;
}

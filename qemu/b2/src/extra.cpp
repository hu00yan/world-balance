// b2 extra: icount vs no-icount wall time and determinism on the bench initrd.
#include "qrunner.hpp"
#include <cstdio>

static const std::vector<std::string> BASE = {
    "qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m", "512",
    "-display", "none", "-no-reboot", "-nodefaults", "-monitor", "none",
    "-rtc", "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd", "initrd.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none", "-serial", "stdio"};

static QemuRun run(const std::vector<std::string>& extra, int n) {
    std::vector<std::string> cmd = BASE;
    for (auto& e : extra) cmd.push_back(e);
    cmd.push_back("-append");
    char app[512];
    std::snprintf(app, sizeof app,
                  "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- %d", n);
    cmd.push_back(app);
    return run_qemu(cmd);
}

int main() {
    struct Variant { const char* label; std::vector<std::string> extra; };
    std::vector<Variant> variants = {
        {"noicount", {}},
        {"icount_s0", {"-icount", "shift=0,sleep=off,align=off"}},
        {"icount_s0_sleepon", {"-icount", "shift=0,sleep=on,align=off"}},
    };
    for (auto& v : variants) {
        for (int i = 0; i < 2; i++) {
            QemuRun r = run(v.extra, 1000000);
            std::string tsc = first_with_prefix(r.lines, "TSC ");
            std::string mono = first_with_prefix(r.lines, "MONO ");
            std::printf("boot+1M %-18s total_wall=%.3f bench_wall=%.3f %s %s\n", v.label, -1.0, r.wall_bench,
                        tsc.c_str(), mono.c_str());
        }
    }
    std::printf("--- 5x determinism icount_s0 n=50M\n");
    std::vector<std::string> seen;
    for (int i = 0; i < 5; i++) {
        QemuRun r = run({"-icount", "shift=0,sleep=off,align=off"}, 50000000);
        std::string key;
        for (auto& l : r.lines)
            if (l.rfind("TSC ", 0) == 0 || l.rfind("MONO ", 0) == 0 || l.rfind("REAL ", 0) == 0 ||
                l.rfind("BENCH_END", 0) == 0)
                key += l + " | ";
        bool dup = false;
        for (auto& s : seen) if (s == key) dup = true;
        if (!dup) seen.push_back(key);
        std::printf("run%d bench_wall=%.4f %.120s...\n", i, r.wall_bench, key.c_str());
    }
    std::printf("unique_full_outputs = %zu\n", seen.size());
    return 0;
}

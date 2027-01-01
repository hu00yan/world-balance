// b2 rep_run: repetitive/loop workloads under tcg and icount.
#include "qrunner.hpp"
#include <cstdio>

static const std::vector<std::string> BASE = {
    "qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m", "512",
    "-display", "none", "-no-reboot", "-nodefaults", "-monitor", "none",
    "-rtc", "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd", "initrd_rep.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none", "-serial", "stdio"};

static QemuRun run(const char* shape, const std::vector<std::string>& extra) {
    std::vector<std::string> cmd = BASE;
    for (auto& e : extra) cmd.push_back(e);
    cmd.push_back("-append");
    std::string app = std::string("console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- ") + shape;
    cmd.push_back(app);
    return run_qemu(cmd);
}

int main() {
    struct V { const char* label; std::vector<std::string> extra; };
    std::vector<V> vs = {{"tcg", {}}, {"icount_s0", {"-icount", "shift=0,sleep=off,align=off"}}};
    for (const char* sh : {"rep", "loop"}) {
        for (auto& v : vs) {
            QemuRun r = run(sh, v.extra);
            std::string h = first_with_prefix(r.lines, "BENCH_END");
            std::printf("%-4s %-10s wall=%.4f %s\n", sh, v.label, r.wall_bench, h.c_str());
        }
    }
    return 0;
}

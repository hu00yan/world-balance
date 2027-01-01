// b2 matrix: speed/shift/rr matrix across TCG icount settings.
#include "qrunner.hpp"
#include <cstdio>
#include <fstream>
#include <cctype>

static const std::vector<std::string> BASE = {
    "qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m", "512",
    "-display", "none", "-no-reboot", "-nodefaults", "-monitor", "none",
    "-rtc", "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd", "initrd.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none", "-serial", "stdio"};

static QemuRun run(const std::vector<std::string>& extra, long long n, const std::string& append_extra,
                   const std::vector<std::string>& pre) {
    std::vector<std::string> cmd = BASE;
    for (auto& p : pre) cmd.push_back(p);
    cmd.push_back("-append");
    char app[512];
    std::snprintf(app, sizeof app,
                  "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- %lld",
                  n);
    cmd.push_back(std::string(app) + append_extra);
    for (auto& e : extra) cmd.push_back(e);
    return run_qemu(cmd);
}

int main(int argc, char** argv) {
    std::string which = argc > 1 ? argv[1] : "all";
    std::vector<std::string> json_rows;
    auto one = [&](const std::string& label, const std::vector<std::string>& extra, long long n = 50000000,
                   const std::string& append_extra = "", const std::vector<std::string>& pre = {}) {
        QemuRun r = run(extra, n, append_extra, pre);
        std::string tsc = first_with_prefix(r.lines, "TSC ");
        std::string mono = first_with_prefix(r.lines, "MONO ");
        std::string real = first_with_prefix(r.lines, "REAL ");
        std::string h = first_with_prefix(r.lines, "BENCH_END");
        std::printf("%-34s wall=%8.4f rc=%d %s | %s | %s | %s\n", label.c_str(), r.wall_bench, r.rc, h.c_str(),
                    tsc.c_str(), mono.c_str(), real.c_str());
        std::fflush(stdout);
        json_rows.push_back("  \"" + label + "\": [{\"wall\": " + std::to_string(r.wall_bench) + ", \"tsc\": \"" +
                            tsc + "\", \"mono\": \"" + mono + "\", \"real\": \"" + real + "\", \"h\": \"" + h +
                            "\", \"rc\": " + std::to_string(r.rc) + "}]");
    };
    if (which == "all" || which == "speed") {
        for (int i = 0; i < 3; i++) one("tcg_noicount#" + std::to_string(i), {}, 50000000);
        for (int i = 0; i < 3; i++)
            one("tcg_icount_s0#" + std::to_string(i), {"-icount", "shift=0,sleep=off,align=off"}, 50000000);
        one("tcg_noicount_nochain", {"-d", "nochain"}, 50000000);
        one("tcg_icount_s0_nochain", {"-d", "nochain", "-icount", "shift=0,sleep=off,align=off"}, 50000000);
    }
    if (which == "all" || which == "shift") {
        for (int sh : {0, 1, 2, 3, 4, 6, 8, 10})
            one("tcg_icount_s" + std::to_string(sh), {"-icount", "shift=" + std::to_string(sh) + ",sleep=off,align=off"},
                20000000);
        one("tcg_icount_auto", {"-icount", "shift=auto,sleep=off,align=off"}, 20000000);
    }
    if (which == "all" || which == "rr") {
        QemuRun r = run({"-rr", "record,rrfile=rr_noicount.bin"}, 1000000, "", {});
        std::printf("rr_noicount rc=%d wall=%.3f\n", r.rc, r.wall_bench);
        for (size_t i = r.lines.size() > 8 ? r.lines.size() - 8 : 0; i < r.lines.size(); i++) {
            std::string low = r.lines[i];
            for (auto& c : low) c = std::tolower((unsigned char)c);
            if (low.find("qemu") != std::string::npos || low.find("replay") != std::string::npos ||
                low.find("icount") != std::string::npos)
                std::printf("    %s\n", r.lines[i].c_str());
        }
    }
    std::ofstream out("matrix_" + which + ".json");
    out << "{\n";
    for (size_t i = 0; i < json_rows.size(); i++) out << json_rows[i] << (i + 1 < json_rows.size() ? "," : "") << "\n";
    out << "}\n";
    return 0;
}

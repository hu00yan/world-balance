// apply_vclk_patch.cpp — kernel patch for a deterministic /proc/uptime.
// Adds CONFIG_DETSIM_VCLK (default off), a kernel tick counter advanced once
// per clock_gettime / gettimeofday syscall (10 ms per tick), and makes
// fs/proc/uptime.c report that counter when booted with `detsim_vclk`.
// Build the kernel with CONFIG_DETSIM_VCLK=y (and CONFIG_X86_X2APIC=y for
// Cloud Hypervisor multi-vCPU), boot with `detsim_vclk` on the cmdline.
#include <fstream>
#include <iostream>
#include <string>

static std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void write_all(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : "/tmp/kernel-root/";
    if (root.empty() || root.back() != '/') root += "/";
    int miss = 0;

    // 1. Kconfig entry
    {
        std::string p = root + "fs/proc/Kconfig";
        std::string s = read_all(p);
        if (s.find("DETSIM_VCLK") == std::string::npos) {
            s += "\nconfig DETSIM_VCLK\n\tbool \"detsim deterministic virtual uptime (/proc/uptime from effect counter)\"\n\tdepends on PROC_FS\n\thelp\n\t  When enabled and booted with detsim_vclk, /proc/uptime reports the\n\t  deterministic virtual tick counter (advanced per clock_gettime /\n\t  gettimeofday syscall) instead of host boottime.\n";
            write_all(p, s);
            std::cout << "patched: fs/proc/Kconfig\n";
        }
    }

    // 2. counter + tick in kernel/time/time.c
    {
        std::string p = root + "kernel/time/time.c";
        std::string s = read_all(p);
        if (s.find("detsim_vclk_tick") == std::string::npos) {
            std::string decl =
                "#ifdef CONFIG_DETSIM_VCLK\n"
                "/* detsim virtual uptime: one tick (10 ms) per clock_gettime/gettimeofday call */\n"
                "bool detsim_vclk_on;\n"
                "static u64 detsim_vclk_ticks;\n"
                "extern void detsim_vclk_tick(void);\n"
                "extern u64 detsim_vclk_get(void);\n\n"
                "void detsim_vclk_tick(void)\n{\n\tif (detsim_vclk_on)\n\t\tdetsim_vclk_ticks++;\n}\n"
                "EXPORT_SYMBOL_GPL(detsim_vclk_tick);\n\n"
                "u64 detsim_vclk_get(void)\n{\n\treturn detsim_vclk_ticks;\n}\n"
                "EXPORT_SYMBOL_GPL(detsim_vclk_get);\n\n"
                "static int __init detsim_vclk_setup(char *str)\n{\n\tdetsim_vclk_on = true;\n\treturn 1;\n}\n"
                "early_param(\"detsim_vclk\", detsim_vclk_setup);\n"
                "#else\nvoid detsim_vclk_tick(void) { }\n#endif\n\n";
            std::string a = "SYSCALL_DEFINE2(gettimeofday, struct __kernel_old_timeval __user *, tv,\n\t\tstruct timezone __user *, tz)\n{\n\tif (likely(tv != NULL)) {";
            size_t pos = s.find(a);
            if (pos == std::string::npos) { std::cerr << "anchor not found: gettimeofday\n"; return 1; }
            s.replace(pos, a.size(), decl + "SYSCALL_DEFINE2(gettimeofday, struct __kernel_old_timeval __user *, tv,\n\t\tstruct timezone __user *, tz)\n{\n\tdetsim_vclk_tick();\n\tif (likely(tv != NULL)) {");
            write_all(p, s);
            std::cout << "patched: kernel/time/time.c\n";
        }
    }

    // 3. tick in kernel/time/posix-timers.c clock_gettime
    {
        std::string p = root + "kernel/time/posix-timers.c";
        std::string s = read_all(p);
        if (s.find("detsim_vclk_tick") == std::string::npos) {
            std::string a = "SYSCALL_DEFINE2(clock_gettime, const clockid_t, which_clock,\n\t\tstruct __kernel_timespec __user *, tp)\n{\n\tconst struct k_clock *kc = clockid_to_kclock(which_clock);";
            size_t pos = s.find(a);
            if (pos == std::string::npos) { std::cerr << "anchor not found: clock_gettime\n"; return 1; }
            s.replace(pos, a.size(), "SYSCALL_DEFINE2(clock_gettime, const clockid_t, which_clock,\n\t\tstruct __kernel_timespec __user *, tp)\n{\n\textern void detsim_vclk_tick(void) __attribute__((weak));\n\tif (detsim_vclk_tick) detsim_vclk_tick();\n\tconst struct k_clock *kc = clockid_to_kclock(which_clock);");
            write_all(p, s);
            std::cout << "patched: kernel/time/posix-timers.c\n";
        }
    }

    // 4. /proc/uptime virtual path
    {
        std::string p = root + "fs/proc/uptime.c";
        std::string s = read_all(p);
        if (s.find("detsim_vclk_get") == std::string::npos) {
            std::string a = "static int uptime_proc_show(struct seq_file *m, void *v)\n{\n\tstruct timespec64 uptime;";
            size_t pos = s.find(a);
            if (pos == std::string::npos) { std::cerr << "anchor not found: uptime.c\n"; return 1; }
            std::string rep =
                "#ifdef CONFIG_DETSIM_VCLK\nextern bool detsim_vclk_on;\nextern u64 detsim_vclk_get(void);\n#endif\n\n"
                "static int uptime_proc_show(struct seq_file *m, void *v)\n{\n\tstruct timespec64 uptime;\n"
                "#ifdef CONFIG_DETSIM_VCLK\n\tif (detsim_vclk_on) {\n\t\tu64 t = detsim_vclk_get();\n\t\tseq_printf(m, \"%llu.%02llu 0.00\\n\", t / 100, t % 100);\n\t\treturn 0;\n\t}\n#endif";
            s.replace(pos, a.size(), rep);
            write_all(p, s);
            std::cout << "patched: fs/proc/uptime.c\n";
        }
    }
    if (miss) return 1;
    std::cout << "DONE\n";
    return 0;
}

// C++ port of kernel/laneA/src/apply_patches.py (kernel patch applier).
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void write_all(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

struct Patch { const char* rel; const char* old_s; const char* new_s; int count; };

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : "/tmp/kernel-root/";
    if (root.empty() || root.back() != '/') root += "/";
    std::vector<Patch> patches = {
        {"arch/x86/include/asm/vdso/gettimeofday.h", "static inline bool arch_vdso_clocksource_ok(const struct vdso_data *vd)\n{\n	return true;\n}", "static inline bool arch_vdso_clocksource_ok(const struct vdso_data *vd)\n{\n	/* detsim: never take the vDSO fast path; fall back to the syscall */\n	return false;\n}", 1},
        {"arch/x86/entry/vdso/vclock_gettime.c", "__kernel_old_time_t __vdso_time(__kernel_old_time_t *t)\n{\n	return __cvdso_time(t);\n}", "__kernel_old_time_t __vdso_time(__kernel_old_time_t *t)\n{\n	/* detsim: route time() through the syscall so the kernel effect layer sees it */\n	struct __kernel_timespec ts;\n	if (clock_gettime_fallback(CLOCK_REALTIME, &ts) == 0) {\n		if (t)\n			*t = ts.tv_sec;\n		return ts.tv_sec;\n	}\n	return __cvdso_time(t);\n}", 1},
    };
    for (auto& p : patches) {
        std::string path = root + p.rel;
        std::string s = read_all(path);
        std::string old_s = p.old_s, new_s = p.new_s;
        if (s.find(new_s) != std::string::npos) { std::cout << "already patched: " << p.rel << "\n"; continue; }
        size_t pos = s.find(old_s);
        if (pos == std::string::npos) {
            // 6.18 renamed the parameter type: const struct vdso_data *vd -> const struct vdso_clock *vc
            std::string alt_old = old_s, alt_new = new_s;
            const std::string from = "const struct vdso_data *vd", to = "const struct vdso_clock *vc";
            for (size_t k; (k = alt_old.find(from)) != std::string::npos;) alt_old.replace(k, from.size(), to);
            for (size_t k; (k = alt_new.find(from)) != std::string::npos;) alt_new.replace(k, from.size(), to);
            pos = s.find(alt_old);
            if (pos != std::string::npos) { old_s = alt_old; new_s = alt_new; }
        }
        if (pos == std::string::npos) { std::cerr << "PATTERN NOT FOUND in " << p.rel << "\n"; return 1; }
        s.replace(pos, old_s.size(), new_s);
        write_all(path, s);
        std::cout << "patched: " << p.rel << "\n";
    }
    {
        std::string path = root + "kernel/time/timekeeping.c";
        std::string s = read_all(path);
        if (s.find("ALLOW_ERROR_INJECTION(ktime_get_real_seconds") != std::string::npos) {
            std::cout << "already patched: kernel/time/timekeeping.c\n";
        } else {
            if (s.find("#include <linux/error-injection.h>") == std::string::npos) {
                size_t idx = s.find("#include <linux/");
                if (idx == std::string::npos) { std::cerr << "PATTERN NOT FOUND: timekeeping include\n"; return 1; }
                s.insert(idx, "#include <linux/error-injection.h>\n");
            }
            std::string old_s = "EXPORT_SYMBOL_GPL(ktime_get_real_seconds);";
            size_t pos = s.find(old_s);
            if (pos == std::string::npos) { std::cerr << "PATTERN NOT FOUND: timekeeping symbol\n"; return 1; }
            s.replace(pos, old_s.size(), old_s + "\nALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO);");
            write_all(path, s);
            std::cout << "patched: kernel/time/timekeeping.c\n";
        }
    }
    std::cout << "DONE\n";
    return 0;
}

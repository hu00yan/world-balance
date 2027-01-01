// C++ port of kernel/arm64/src/apply_arm64_vdso_patch.py (kernel patch applier).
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
        {"drivers/clocksource/arm_arch_timer.c", "#ifdef CONFIG_GENERIC_GETTIMEOFDAY\nstatic enum vdso_clock_mode vdso_default = VDSO_CLOCKMODE_ARCHTIMER;\n#else", "#ifdef CONFIG_GENERIC_GETTIMEOFDAY\nstatic enum vdso_clock_mode vdso_default = VDSO_CLOCKMODE_NONE;\n#else", 1},
        {"arch/arm64/kernel/vdso/vgetrandom.c", "	if (alternative_has_cap_likely(ARM64_HAS_FPSIMD))\n		return __cvdso_getrandom(buffer, len, flags, opaque_state, opaque_len);\n\n	if (unlikely(opaque_len == ~0UL && !buffer && !len && !flags))\n		return -ENOSYS;\n	return getrandom_syscall(buffer, len, flags);", "	(void)opaque_state; (void)opaque_len;\n	return getrandom_syscall(buffer, len, flags);", 1},
    };
    for (auto& p : patches) {
        std::string path = root + p.rel;
        std::string s = read_all(path);
        std::string old_s = p.old_s, new_s = p.new_s;
        if (s.find(new_s) != std::string::npos) { std::cout << "already patched: " << p.rel << "\n"; continue; }
        size_t pos = s.find(old_s);
        if (pos == std::string::npos) { std::cerr << "PATTERN NOT FOUND in " << p.rel << "\n"; return 1; }
        s.replace(pos, old_s.size(), new_s);
        write_all(path, s);
        std::cout << "patched: " << p.rel << "\n";
    }
    std::cout << "DONE\n";
    return 0;
}

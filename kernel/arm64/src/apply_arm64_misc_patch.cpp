// C++ port of the ARM64 misc kernel patch (whitelist ktime_get_real_seconds for fmod_ret).
#include <fstream>
#include <iostream>
#include <string>

static std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void write_all(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : "./linux-6.12.99/";
    if (root.empty() || root.back() != '/') root += "/";
    std::string path = root + "kernel/time/timekeeping.c";
    std::string s = read_all(path);
    if (s.find("ALLOW_ERROR_INJECTION(ktime_get_real_seconds") != std::string::npos) {
        std::cout << "already patched\n";
        return 0;
    }
    std::string old_s = "EXPORT_SYMBOL_GPL(ktime_get_real_seconds);";
    size_t pos = s.find(old_s);
    if (pos == std::string::npos) { std::cerr << "PATTERN NOT FOUND in kernel/time/timekeeping.c\n"; return 1; }
    s.replace(pos, old_s.size(), old_s + "\nALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO);");
    write_all(path, s);
    std::cout << "patched: kernel/time/timekeeping.c\n";
    return 0;
}

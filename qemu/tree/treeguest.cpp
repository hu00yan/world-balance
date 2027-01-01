// treeguest.cpp — /init guest for the QEMU snapshot tree (ported from
// qemu/tree/treeguest.go). Prints TREE_READY H0=<hash>, reads one console line
// and prints TREE_LEAF input=<inp> H=<sha256(h0 + "\n" + inp + "\n")>, then halts.
#include "../../tools/wb_util.hpp"

#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

using namespace wbu;

#if defined(__x86_64__) && defined(__linux__)
static long raw_syscall5(long nr, long a1, long a2, long a3, long a4, long a5) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return ret;
}
static void sys_mount(const char* src, const char* tgt, const char* fs) {
    ::mkdir(tgt, 0755);
    raw_syscall5(165, (long)src, (long)tgt, (long)fs, 0, 0);
}
static void halt() {
    raw_syscall5(169, 0xfee1dead, 672274793, 0x4321fedc, 0, 0);
    while (true) pause();
}
#else
static void sys_mount(const char*, const char*, const char*) {}
static void halt() { while (true) pause(); }
#endif

static std::string compute() {
    std::string data;
    data.reserve(200000 * 8);
    u64 x = 0x9e3779b97f4a7c15ULL;
    for (int i = 0; i < 200000; i++) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        for (int b = 0; b < 8; b++) data.push_back((char)((x >> (8 * b)) & 0xff));
    }
    return sha256_hex(data);
}

int main() {
    sys_mount("proc", "/proc", "proc");
    sys_mount("sysfs", "/sys", "sysfs");
    sys_mount("devtmpfs", "/dev", "devtmpfs");
    std::string h0 = compute();
    int tty = ::open("/dev/ttyS0", O_RDWR);
    if (tty < 0) tty = 1;
    std::string msg = "\nTREE_READY H0=" + h0 + "\n";
    ssize_t w = ::write(tty, msg.data(), msg.size());
    (void)w;
    std::string line;
    char buf[16];
    while (true) {
        ssize_t n = ::read(tty, buf, sizeof buf);
        if (n <= 0) {
            usleep(10000);
            continue;
        }
        bool got = false;
        for (ssize_t i = 0; i < n; i++) {
            line.push_back(buf[i]);
            if (buf[i] == '\n') {
                got = true;
                break;
            }
        }
        if (got) break;
    }
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
    std::string sum = sha256_hex(h0 + "\n" + line + "\n");
    std::string out = "TREE_LEAF input=" + line + " H=" + sum + "\n";
    w = ::write(tty, out.data(), out.size());
    (void)w;
    halt();
    return 0;
}

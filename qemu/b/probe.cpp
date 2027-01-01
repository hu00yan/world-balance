// qemu/b guest probe: mixed time/rdtsc/getrandom workload across 4 threads, sha256 over the result.
#include <atomic>
#include <chrono>
#include <mutex>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/mount.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../tools/wb_util.hpp"

namespace wbu {
using Ctx = sha256_impl::Ctx;
using sha256_impl::init;
using sha256_impl::update;
using sha256_impl::final_hex;
}  // namespace wbu

struct Timespec { int64_t sec, nsec; };

static void clock_gt(int clk, int64_t& sec, int64_t& nsec) {
    Timespec ts{};
    syscall(228, clk, &ts);
    sec = ts.sec;
    nsec = ts.nsec;
}

static uint64_t rdtsc() {
    uint32_t lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static void getrandom_bytes(int n, std::vector<unsigned char>& b) {
    b.assign(n, 0);
    long r = syscall(318, b.data(), (size_t)n, 0);
    (void)r;
}

static void mix_u64(wbu::Ctx& h, uint64_t v) {
    unsigned char b[8];
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(v >> (8 * i));
    wbu::update(h, b, 8);
}
static void mix_str(wbu::Ctx& h, const std::string& s) { wbu::update(h, (const unsigned char*)s.data(), s.size()); }

static std::atomic<int64_t> counter{0};

struct WorkerOut { std::string sum; };

static void worker(int id, WorkerOut* out) {
    wbu::Ctx h;
    wbu::init(h);
    mix_str(h, "worker-" + std::to_string(id));
    int64_t lops = 0;
    std::mutex mu;
    for (int j = 0; j < 20000; j++) {
        counter.fetch_add(1);
        lops++;
        if (j % 2000 == 0) {
            int64_t s, ns;
            clock_gt(1, s, ns);
            mix_u64(h, (uint64_t)s);
            mix_u64(h, (uint64_t)ns);
            mix_u64(h, rdtsc());
            std::lock_guard<std::mutex> lk(mu);
        }
        if (j % 5000 == 0) usleep(100);
    }
    mix_u64(h, (uint64_t)lops);
    out[id].sum = wbu::final_hex(h);
}

int main() {
    mkdir("/proc", 0755);
    syscall(165, "proc", "/proc", "proc", 0, "");
    std::printf("PROBE_START\n");
    int64_t ms0, ns0, rs0, rns0;
    clock_gt(1, ms0, ns0);
    clock_gt(0, rs0, rns0);
    uint64_t t0 = rdtsc();
    std::vector<unsigned char> rnd;
    getrandom_bytes(32, rnd);
    std::printf("mono0=%lld.%09lld\n", (long long)ms0, (long long)ns0);
    std::printf("real0=%lld.%09lld\n", (long long)rs0, (long long)rns0);
    std::printf("rdtsc0=%llu\n", (unsigned long long)t0);
    std::string rnd_hex;
    for (unsigned char c : rnd) { char b[3]; std::snprintf(b, sizeof b, "%02x", c); rnd_hex += b; }
    std::printf("random=%s\n", rnd_hex.c_str());

    auto start = std::chrono::steady_clock::now();
    WorkerOut outs[4];
    std::vector<std::thread> ths;
    for (int i = 0; i < 4; i++) ths.emplace_back(worker, i, outs);
    for (auto& t : ths) t.join();
    auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count();

    int64_t ms1, ns1, rs1, rns1;
    clock_gt(1, ms1, ns1);
    clock_gt(0, rs1, rns1);
    uint64_t t1 = rdtsc();
    std::printf("mono1=%lld.%09lld\n", (long long)ms1, (long long)ns1);
    std::printf("real1=%lld.%09lld\n", (long long)rs1, (long long)rns1);
    std::printf("rdtsc1=%llu\n", (unsigned long long)t1);
    std::printf("elapsed=%lld\n", (long long)elapsed);
    std::printf("counter=%lld\n", (long long)counter.load());

    wbu::Ctx H;
    wbu::init(H);
    for (int i = 0; i < 4; i++) {
        // each worker sum is a 32-byte digest in hex; raw bytes in Go, so decode
        std::string raw;
        for (size_t k = 0; k + 1 < outs[i].sum.size(); k += 2) {
            unsigned v = (unsigned)std::stoul(outs[i].sum.substr(k, 2), nullptr, 16);
            raw.push_back((char)v);
        }
        wbu::update(H, (const unsigned char*)raw.data(), raw.size());
    }
    mix_u64(H, (uint64_t)ms0);
    mix_u64(H, (uint64_t)ns0);
    mix_u64(H, (uint64_t)rs0);
    mix_u64(H, (uint64_t)rns0);
    mix_u64(H, t0);
    wbu::update(H, rnd.data(), rnd.size());
    mix_u64(H, (uint64_t)ms1);
    mix_u64(H, (uint64_t)ns1);
    mix_u64(H, (uint64_t)rs1);
    mix_u64(H, (uint64_t)rns1);
    mix_u64(H, t1);
    std::printf("H=%s\n", wbu::final_hex(H).c_str());
    std::printf("PROBE_END\n");

    if (getpid() != 1) return 0;
    std::string cmdline;
    if (wbu::read_file("/proc/cmdline", cmdline) && cmdline.find("detsim_forever") != std::string::npos) {
        for (;;) sleep(3600);
    }
    syscall(169, 0x4321fedc);  // reboot(LINUX_REBOOT_CMD_POWER_OFF)
    for (;;) pause();
}

// scale.cpp — run coord_qemu and record wall time plus peak RSS of QEMU guests
// (ported from cluster/scripts/scale.py).
#include "../../tools/wb_util.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

struct ProcRow { int ppid = 0; long rss_kb = 0; std::string comm; };

std::map<int, ProcRow> ps_table() {
    std::map<int, ProcRow> rows;
    for (const auto& name : list_dir("/proc")) {
        if (name.empty() || !std::isdigit((unsigned char)name[0])) continue;
        std::string data;
        if (!read_file("/proc/" + name + "/stat", data)) continue;
        // pid (comm) state ppid ... rss field 24 (1-based), in pages
        auto lp = data.find('(');
        auto rp = data.rfind(')');
        if (lp == std::string::npos || rp == std::string::npos) continue;
        std::string comm = data.substr(lp + 1, rp - lp - 1);
        auto rest = split_ws(data.substr(rp + 2));
        if (rest.size() < 22) continue;
        ProcRow r;
        r.ppid = std::atoi(rest[1].c_str());
        long pages = std::atol(rest[21].c_str());
        long ps = ::sysconf(_SC_PAGESIZE);
        r.rss_kb = pages * (ps > 0 ? ps / 1024 : 4);
        r.comm = comm;
        rows[std::atoi(name.c_str())] = r;
    }
    return rows;
}

std::vector<int> descendants(const std::map<int, ProcRow>& rows, int root) {
    std::map<int, std::vector<int>> kids;
    for (auto& kv : rows) kids[kv.second.ppid].push_back(kv.first);
    std::vector<int> out, stack{root};
    while (!stack.empty()) {
        int p = stack.back();
        stack.pop_back();
        out.push_back(p);
        auto it = kids.find(p);
        if (it != kids.end())
            for (int k : it->second) stack.push_back(k);
    }
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    int nodes = 2;
    u64 seed = 7;
    i64 end_ms = 100;
    std::string out = "out/scale";
    std::string kernel;
    int fault_node = -1, fault_pct = 100;
    i64 fault_from = 0, fault_to = 0;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--nodes") nodes = std::atoi(val().c_str());
        else if (a == "--seed") seed = std::strtoull(val().c_str(), nullptr, 10);
        else if (a == "--end-ms") end_ms = std::atoll(val().c_str());
        else if (a == "--out") out = val();
        else if (a == "--kernel") kernel = val();
        else if (a == "--fault-node") fault_node = std::atoi(val().c_str());
        else if (a == "--fault-pct") fault_pct = std::atoi(val().c_str());
        else if (a == "--fault-from-ms") fault_from = std::atoll(val().c_str());
        else if (a == "--fault-to-ms") fault_to = std::atoll(val().c_str());
    }
    std::string root = dir_name(exe_dir());
    std::vector<std::string> cmd = {root + "/bin/coord_qemu", "--nodes", std::to_string(nodes),
                                    "--seed", std::to_string(seed), "--end-ms", std::to_string(end_ms),
                                    "--out", out};
    if (!kernel.empty()) {
        cmd.push_back("--kernel");
        cmd.push_back(kernel);
    }
    if (fault_node >= 0) {
        cmd.push_back("--fault-node");
        cmd.push_back(std::to_string(fault_node));
        cmd.push_back("--fault-pct");
        cmd.push_back(std::to_string(fault_pct));
        cmd.push_back("--fault-from-ms");
        cmd.push_back(std::to_string(fault_from));
        cmd.push_back("--fault-to-ms");
        cmd.push_back(std::to_string(fault_to));
    }
    auto t0 = std::chrono::steady_clock::now();
    int pfd[2];
    if (::pipe(pfd) != 0) return 1;
    pid_t pid = ::fork();
    if (pid == 0) {
        ::dup2(pfd[1], 1);
        ::dup2(pfd[1], 2);
        ::close(pfd[0]);
        ::close(pfd[1]);
        std::vector<char*> cargs;
        for (auto& a : cmd) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    ::close(pfd[1]);
    std::string lines;
    std::thread reader([&]() {
        char buf[4096];
        ssize_t n;
        while ((n = ::read(pfd[0], buf, sizeof buf)) > 0) lines.append(buf, (size_t)n);
    });
    long peak_qemu = 0, peak_coord = 0;
    int status = 0;
    while (true) {
        pid_t r = ::waitpid(pid, &status, WNOHANG);
        if (r == pid) break;
        auto rows = ps_table();
        auto desc = descendants(rows, pid);
        long qsum = 0;
        for (int d : desc) {
            auto it = rows.find(d);
            if (it == rows.end()) continue;
            if (starts_with(it->second.comm, "qemu-system")) qsum += it->second.rss_kb;
        }
        auto self = rows.find(pid);
        if (self != rows.end()) peak_coord = std::max(peak_coord, self->second.rss_kb);
        peak_qemu = std::max(peak_qemu, qsum);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    reader.join();
    ::close(pfd[0]);
    double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fputs(lines.c_str(), stdout);
    int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    std::printf("SCALE nodes=%d seed=%llu end_ms=%lld wall_s=%.2f peak_qemu_rss_mb=%.1f peak_coord_rss_mb=%.1f rc=%d\n",
                nodes, (unsigned long long)seed, (long long)end_ms, wall, peak_qemu / 1024.0,
                peak_coord / 1024.0, rc);
    return rc;
}

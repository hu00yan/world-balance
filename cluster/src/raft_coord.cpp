// raft_coord.cpp — 2-node shared-deadline Raft coordinator (ported from
// cluster/raft/raft_clock_coord.py). Spawns the relay binary and two QEMU
// guests, then steps both against the same virtual deadline each slice.
#include "raft_host.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace wbu;
using namespace rafthost;

namespace {

std::string root_dir() { return dir_name(dir_name(exe_dir())); }  // repo root from cluster/bin

struct Opts {
    std::string out;
    std::string kernel, initrd, qemu, relay;
    int runs = 1;
    i64 seed = 7;
    int n = 20;
    i64 slice_ms = 20;
    i64 max_virtual_ms = 12000;
    int port_a = 16301, port_b = 16302;
    int shift = 0;
};

bool parse_result(const std::string& console, std::map<std::string, std::string>& kv) {
    auto lines = split_lines(read_text(console));
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (it->find("RAFT_RESULT") == std::string::npos) continue;
        std::map<std::string, std::string> m;
        for (auto& t : split_ws(*it)) {
            auto eq = t.find('=');
            if (eq != std::string::npos) m[t.substr(0, eq)] = t.substr(eq + 1);
        }
        kv = m;
        return true;
    }
    return false;
}

bool run_once(const Opts& o, std::map<std::string, std::string>& fields) {
    make_dirs(o.out);
    int pfd[2];
    if (::pipe(pfd) != 0) return false;
    pid_t rpid = ::fork();
    if (rpid == 0) {
        ::dup2(pfd[1], 1);
        ::dup2(pfd[1], 2);
        ::close(pfd[0]);
        ::close(pfd[1]);
        // redirect relay output to relay.log
        std::string logpath = o.out + "/relay.log";
        FILE* lf = std::fopen(logpath.c_str(), "wb");
        if (lf) {
            ::dup2(::fileno(lf), 1);
            ::dup2(::fileno(lf), 2);
        }
        std::vector<std::string> argv = {o.relay, std::to_string(o.seed), std::to_string(o.port_a),
                                         std::to_string(o.port_b), "0", "0"};
        std::vector<char*> cargs;
        for (auto& a : argv) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    ::close(pfd[1]);
    ::close(pfd[0]);
    usleep(300000);
    std::vector<Guest> qs(2);
    std::vector<int> ports = {o.port_a, o.port_b};
    for (int gid = 0; gid < 2; gid++) {
        std::string append = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 id=" +
                             std::to_string(gid) + " ip=10.0.0." + std::to_string(gid + 1) +
                             " seed=" + std::to_string(o.seed) + " n=" + std::to_string(o.n);
        spawn_guest(qs[gid], gid, o.out, o.qemu, o.kernel, o.initrd, ports[0], 2, append, o.shift, false,
                    "rclock");
    }
    bool ok = false;
    for (int i = 0; i < 2; i++) {
        if (!qs[i].qmp.open(qs[i].qmp_path) || !qs[i].serial.open(qs[i].ser_path)) {
            for (auto& g : qs) kill_guest(g);
            return false;
        }
    }
    for (int i = 0; i < 2; i++) {
        Json h;
        while (true) {
            if (!qs[i].serial.recv(h)) break;
            if (h.at("type").str_or("") == "hello") break;
        }
        qs[i].base = h.at("base").i64_or(0);
        qs[i].qmp.simple("stop");
    }
    for (int i = 0; i < 2; i++) {
        qs[i].qmp.simple("cont");
        Json c = Json::object();
        c.set("cmd", Json::string("sync"));
        qs[i].serial.send(c);
    }
    for (int i = 0; i < 2; i++) {
        while (true) {
            Json r;
            if (!qs[i].serial.recv(r)) break;
            if (r.at("type").str_or("") == "sync") {
                qs[i].base = r.at("base").i64_or(0);
                break;
            }
        }
        qs[i].qmp.simple("stop");
    }
    i64 slice_ns = o.slice_ms * 1000000LL;
    i64 max_ns = o.max_virtual_ms * 1000000LL;
    i64 D = slice_ns;
    i64 max_skew = 0;
    double t0 = wall_s();
    while (D <= max_ns) {
        bool all = true;
        for (int i = 0; i < 2; i++)
            if (read_text(qs[i].console).find("RAFT_RESULT") == std::string::npos) all = false;
        if (all) break;
        for (int i = 0; i < 2; i++) {
            qs[i].qmp.simple("cont");
            Json c = Json::object();
            c.set("cmd", Json::string("runto"));
            c.set("target", Json::integer(qs[i].base + D));
            qs[i].serial.send(c);
        }
        std::vector<i64> ats(2, 0);
        std::vector<std::thread> ts;
        for (int i = 0; i < 2; i++) {
            ts.emplace_back([&qs, i, &ats]() {
                while (true) {
                    Json r;
                    if (!qs[i].serial.recv(r)) return;
                    if (r.at("type").str_or("") == "done") {
                        qs[i].qmp.simple("stop");
                        ats[i] = r.at("at").i64_or(0);
                        return;
                    }
                }
            });
        }
        for (auto& t : ts) t.join();
        i64 skew = std::abs(ats[0] - ats[1]);
        if (skew > max_skew) max_skew = skew;
        if (D <= slice_ns * 3)
            std::printf("SLICE D=%.1fms ats=[%.2f, %.2f] skew=%.2fms\n", D / 1e6, ats[0] / 1e6,
                        ats[1] / 1e6, skew / 1e6);
        D += slice_ns;
    }
    double wall = wall_s() - t0;
    std::vector<std::string> res;
    for (int i = 0; i < 2; i++) {
        auto lines = split_lines(read_text(qs[i].console));
        std::string last;
        for (auto& l : lines)
            if (l.find("RAFT_RESULT") != std::string::npos) last = l;
        res.push_back(last);
    }
    std::printf("GATED wall_s=%.2f virtual_ms_reached=%lld max_skew_ms=%.2f\n", wall,
                (long long)(D / 1000000), max_skew / 1e6);
    for (auto& l : res) std::printf("%s\n", l.c_str());
    ok = !res[0].empty() && !res[1].empty();
    if (ok) {
        std::vector<std::map<std::string, std::string>> fields2;
        for (auto& l : res) {
            std::map<std::string, std::string> m;
            for (auto& t : split_ws(l)) {
                auto eq = t.find('=');
                if (eq != std::string::npos) m[t.substr(0, eq)] = t.substr(eq + 1);
            }
            fields2.push_back(m);
        }
        bool same = fields2[0]["cmd_hash"] == fields2[1]["cmd_hash"] &&
                    fields2[0]["log_hash"] == fields2[1]["log_hash"] &&
                    fields2[0]["state_hash"] == fields2[1]["state_hash"];
        std::printf("GATED_RESULT %s\n", same ? "PASS" : "MISMATCH");
        if (same) fields = fields2[0];
        ok = same;
    }
    if (!ok) std::printf("GATED_RESULT FAIL (missing RAFT_RESULT)\n");
    std::fflush(stdout);
    ::kill(rpid, SIGTERM);
    int st = 0;
    ::waitpid(rpid, &st, 0);
    for (auto& g : qs) kill_guest(g);
    return ok;
}

}  // namespace

int main(int argc, char** argv) {
    Opts o;
    std::string root = root_dir();
    const char* wbk = std::getenv("WB_KERNEL");
    o.kernel = wbk && *wbk ? wbk : root + "/cluster/.cache/vmlinuz-virt";
    o.initrd = root + "/cluster/out/raft_initrd.cpio.gz";
    o.out = root + "/cluster/out/raft_gated";
    o.relay = root + "/cluster/bin/relay";
    o.qemu = which("qemu-system-x86_64");
    if (o.qemu.empty()) o.qemu = "/opt/homebrew/bin/qemu-system-x86_64";
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--out") o.out = val();
        else if (a == "--kernel") o.kernel = val();
        else if (a == "--initrd") o.initrd = val();
        else if (a == "--qemu") o.qemu = val();
        else if (a == "--relay") o.relay = val();
        else if (a == "--runs") o.runs = std::atoi(val().c_str());
        else if (a == "--seed") o.seed = std::atoll(val().c_str());
        else if (a == "--n") o.n = std::atoi(val().c_str());
        else if (a == "--slice-ms") o.slice_ms = std::atoll(val().c_str());
        else if (a == "--max-virtual-ms") o.max_virtual_ms = std::atoll(val().c_str());
        else if (a == "--port-a") o.port_a = std::atoi(val().c_str());
        else if (a == "--port-b") o.port_b = std::atoi(val().c_str());
        else if (a == "--shift") o.shift = std::atoi(val().c_str());
    }
    bool ok = true;
    std::vector<std::tuple<int, std::string, std::string, std::string>> rows;
    std::string base_out = o.out;
    for (int i = 0; i < o.runs; i++) {
        Opts oo = o;
        oo.out = base_out + "/run" + std::to_string(i);
        oo.port_a = o.port_a + i * 4;
        oo.port_b = o.port_b + i * 4;
        std::map<std::string, std::string> f;
        bool r = run_once(oo, f);
        if (!r) {
            ok = false;
            rows.push_back({i, "FAIL", "FAIL", "FAIL"});
        } else {
            rows.push_back({i, f["cmd_hash"], f["log_hash"], f["state_hash"]});
        }
    }
    if (o.runs > 1) {
        for (auto& row : rows)
            std::printf("RAFT_MATRIX run=%d cmd_hash=%s log_hash=%s state_hash=%s\n", std::get<0>(row),
                        std::get<1>(row).c_str(), std::get<2>(row).c_str(), std::get<3>(row).c_str());
        bool same = true;
        for (auto& row : rows)
            if (std::get<1>(row) != std::get<1>(rows[0]) || std::get<2>(row) != std::get<2>(rows[0]) ||
                std::get<3>(row) != std::get<3>(rows[0]))
                same = false;
        ok = ok && same;
        std::printf("GATED_MATRIX %s\n", (same && ok) ? "PASS" : "FAIL");
    }
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}

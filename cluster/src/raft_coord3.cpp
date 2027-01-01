// raft_coord3.cpp — shared-clock gated 3-node Raft coordinator with optional
// leader kill fault (ported from cluster/raft/raft_clock_coord3.py).
#include "raft_host.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <string>
#include <vector>

using namespace wbu;
using namespace rafthost;

namespace {

std::string root_dir() { return dir_name(exe_dir()); }  // cluster/ from cluster/bin

struct Opts {
    std::string out_base = "/tmp/raftguest/gated3";
    int nodes = 3;
    std::string kernel, initrd, qemu;
    i64 seed = 7;
    int n = 20;
    int fault_k = -1;
    bool fault = false;
    i64 slice_ms = 20;
    i64 max_virtual_ms = 30000;
    int shift = 0;
    int port_base = 16401;
    int runs = 1;
};

struct NodeResult {
    std::string cmd_hash, log_hash, state_hash, sets;
};

bool get_result(const std::string& console, NodeResult& r) {
    auto lines = split_lines(read_text(console));
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (it->find("RAFT_RESULT") == std::string::npos) continue;
        std::map<std::string, std::string> kv;
        for (auto& t : split_ws(*it)) {
            auto eq = t.find('=');
            if (eq != std::string::npos) kv[t.substr(0, eq)] = t.substr(eq + 1);
        }
        r.cmd_hash = kv["cmd_hash"];
        r.log_hash = kv["log_hash"];
        r.state_hash = kv["state_hash"];
        r.sets = kv["sets"];
        return true;
    }
    return false;
}

struct RunResult {
    bool ok = false;
    std::string cmd_hash, log_hash, state_hash;
    int killed = -1;
};

RunResult run_once(const Opts& o) {
    RunResult res;
    std::string out = o.out_base;
    make_dirs(out);
    int n = o.nodes;
    std::vector<int> ports;
    for (int i = 0; i < n; i++) ports.push_back(o.port_base + i);
    TcpRelay relay;
    relay.listen_on(ports);
    std::vector<Guest> qs(n);
    for (int gid = 0; gid < n; gid++) {
        std::string append = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 branch=" +
                             std::string(o.fault ? "1" : "0") + " nodes=" + std::to_string(n) +
                             " fault_k=" + std::to_string(o.fault_k) + " id=" + std::to_string(gid) +
                             " ip=10.0.0." + std::to_string(gid + 1) + " seed=" + std::to_string(o.seed) +
                             " n=" + std::to_string(o.n);
        spawn_guest(qs[gid], gid, out, o.qemu, o.kernel, o.initrd, o.port_base, n, append, o.shift,
                    false, "rc3");
    }
    relay.start();
    for (int i = 0; i < n; i++) {
        if (!qs[i].qmp.open(qs[i].qmp_path) || !qs[i].serial.open(qs[i].ser_path)) {
            std::fprintf(stderr, "guest open failed\n");
            for (auto& g : qs) kill_guest(g);
            return res;
        }
    }
    for (int i = 0; i < n; i++) {
        Json h;
        while (true) {
            if (!qs[i].serial.recv(h)) break;
            if (h.at("type").str_or("") == "hello") break;
        }
        qs[i].base = h.at("base").i64_or(0);
        qs[i].qmp.simple("stop");
    }
    for (int i = 0; i < n; i++) {
        qs[i].qmp.simple("cont");
        Json c = Json::object();
        c.set("cmd", Json::string("sync"));
        qs[i].serial.send(c);
    }
    for (int i = 0; i < n; i++) {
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
    i64 D = 0;
    i64 max_skew = 0;
    int killed = -1;
    bool fault_sent = false;
    double t0 = wall_s();
    while (D < max_ns) {
        std::vector<int> active;
        for (int i = 0; i < n; i++)
            if (!qs[i].dead) active.push_back(i);
        bool all_done = !active.empty();
        for (int i : active)
            if (read_text(qs[i].console).find("RAFT_RESULT") == std::string::npos) all_done = false;
        if (all_done) break;
        if (o.fault_k >= 0 && killed < 0) {
            if (!fault_sent) {
                std::string marker = "set k" + std::to_string(o.fault_k - 1) + " ";
                bool ready = false, caught_up = true;
                for (int i : active) {
                    std::string t = read_text(qs[i].console);
                    if (t.find("FAULT_READY") != std::string::npos) ready = true;
                    if (t.find(marker) == std::string::npos) caught_up = false;
                }
                if (ready && caught_up) {
                    for (int i : active) {
                        if (read_text(qs[i].console).find("FAULT_READY") != std::string::npos) {
                            Json c = Json::object();
                            c.set("cmd", Json::string("fault"));
                            c.set("crash", Json::boolean(true));
                            qs[i].serial.send(c);
                            fault_sent = true;
                            std::printf("FAULT_SENT id=%d virtual_ms=%lld wall_s=%.2f\n", i,
                                        (long long)(D / 1000000), wall_s() - t0);
                            std::fflush(stdout);
                            break;
                        }
                    }
                }
            } else {
                for (int i : active) {
                    if (read_text(qs[i].console).find("FAULT_SHUTDOWN") != std::string::npos) {
                        qs[i].qmp.simple("stop");
                        qs[i].dead = true;
                        killed = i;
                        std::printf("FAULT_KILLED id=%d virtual_ms=%lld wall_s=%.2f\n", i,
                                    (long long)(D / 1000000), wall_s() - t0);
                        std::fflush(stdout);
                        break;
                    }
                }
            }
        }
        active.clear();
        for (int i = 0; i < n; i++)
            if (!qs[i].dead) active.push_back(i);
        D += slice_ns;
        for (int i : active) {
            qs[i].qmp.simple("cont");
            Json c = Json::object();
            c.set("cmd", Json::string("runto"));
            c.set("target", Json::integer(qs[i].base + D));
            qs[i].serial.send(c);
        }
        std::map<int, i64> ats;
        std::mutex ats_mu;
        std::vector<std::thread> ts;
        for (int i : active) {
            ts.emplace_back([&qs, i, &ats, &ats_mu]() {
                while (true) {
                    Json r;
                    if (!qs[i].serial.recv(r)) return;
                    if (r.at("type").str_or("") == "done") {
                        qs[i].qmp.simple("stop");
                        std::lock_guard<std::mutex> lk(ats_mu);
                        ats[i] = r.at("at").i64_or(0);
                        return;
                    }
                }
            });
        }
        for (auto& t : ts) t.join();
        if (!ats.empty()) {
            i64 mn = ats.begin()->second, mx = mn;
            for (auto& kv : ats) {
                mn = std::min(mn, kv.second);
                mx = std::max(mx, kv.second);
            }
            if (mx - mn > max_skew) max_skew = mx - mn;
        }
    }
    double wall = wall_s() - t0;
    std::map<int, NodeResult> results;
    for (int i = 0; i < n; i++) {
        if (qs[i].dead) continue;
        NodeResult r;
        if (get_result(qs[i].console, r)) results[i] = r;
    }
    std::printf("GATED3 wall_s=%.2f virtual_ms_reached=%lld max_skew_ms=%.2f killed=%d\n", wall,
                (long long)(D / 1000000), max_skew / 1e6, killed);
    for (auto& kv : results)
        std::printf("RAFT_NODE id=%d cmd_hash=%s log_hash=%s state_hash=%s sets=%s\n", kv.first,
                    kv.second.cmd_hash.c_str(), kv.second.log_hash.c_str(), kv.second.state_hash.c_str(),
                    kv.second.sets.c_str());
    int expected = n - (killed >= 0 ? 1 : 0);
    if ((int)results.size() != expected) {
        std::printf("GATED3_RESULT FAIL got %zu results expected %d\n", results.size(), expected);
        res.ok = false;
    } else {
        std::set<std::tuple<std::string, std::string, std::string>> vals;
        for (auto& kv : results)
            vals.insert({kv.second.cmd_hash, kv.second.log_hash, kv.second.state_hash});
        if (vals.size() != 1) {
            std::printf("GATED3_RESULT MISMATCH\n");
            res.ok = false;
        } else {
            auto [ch, lh, sh] = *vals.begin();
            std::printf("GATED3_RESULT PASS cmd_hash=%s log_hash=%s state_hash=%s\n", ch.c_str(), lh.c_str(),
                        sh.c_str());
            res.ok = true;
            res.cmd_hash = ch;
            res.log_hash = lh;
            res.state_hash = sh;
            res.killed = killed;
        }
    }
    std::fflush(stdout);
    relay.stop();
    for (auto& g : qs) kill_guest(g);
    return res;
}

}  // namespace

int main(int argc, char** argv) {
    Opts o;
    std::string root = root_dir();
    const char* wbk = std::getenv("WB_KERNEL");
    o.kernel = wbk && *wbk ? wbk : root + "/.cache/vmlinuz-virt";
    o.initrd = root + "/out/raft_initrd.cpio.gz";
    o.qemu = which("qemu-system-x86_64");
    if (o.qemu.empty()) o.qemu = "/opt/homebrew/bin/qemu-system-x86_64";
    const char* home = std::getenv("HOME");
    if (o.kernel.find("vmlinuz-virt") != std::string::npos && !path_exists(o.kernel) && home)
        o.kernel = std::string(home) + "/.capy/work/detsim-lf/vmlinuz-virt";
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--out") o.out_base = val();
        else if (a == "--nodes") o.nodes = std::atoi(val().c_str());
        else if (a == "--kernel") o.kernel = val();
        else if (a == "--initrd") o.initrd = val();
        else if (a == "--qemu") o.qemu = val();
        else if (a == "--seed") o.seed = std::atoll(val().c_str());
        else if (a == "--n") o.n = std::atoi(val().c_str());
        else if (a == "--fault-k") o.fault_k = std::atoi(val().c_str());
        else if (a == "--fault") o.fault = true;
        else if (a == "--slice-ms") o.slice_ms = std::atoll(val().c_str());
        else if (a == "--max-virtual-ms") o.max_virtual_ms = std::atoll(val().c_str());
        else if (a == "--shift") o.shift = std::atoi(val().c_str());
        else if (a == "--port-base") o.port_base = std::atoi(val().c_str());
        else if (a == "--runs") o.runs = std::atoi(val().c_str());
    }
    if (o.fault && o.fault_k < 0) o.fault_k = 8;
    if (!o.fault) o.fault_k = -1;
    bool ok = true;
    std::vector<std::tuple<int, std::string, std::string, std::string>> rows;
    std::string base_out = o.out_base;
    for (int i = 0; i < o.runs; i++) {
        Opts oo = o;
        oo.out_base = base_out + "/run" + std::to_string(i);
        oo.port_base = o.port_base + i * 10;
        RunResult r = run_once(oo);
        if (!r.ok) {
            ok = false;
            rows.push_back({i, "FAIL", "FAIL", "FAIL"});
            std::printf("RAFT3_MATRIX run=%d FAIL\n", i);
        } else {
            rows.push_back({i, r.cmd_hash, r.log_hash, r.state_hash});
            std::printf("RAFT3_MATRIX run=%d cmd_hash=%s log_hash=%s state_hash=%s killed=%d\n", i,
                        r.cmd_hash.c_str(), r.log_hash.c_str(), r.state_hash.c_str(), r.killed);
        }
        std::fflush(stdout);
    }
    if (o.runs > 1) {
        bool same = true;
        for (auto& row : rows) {
            if (std::get<1>(row) != std::get<1>(rows[0]) || std::get<2>(row) != std::get<2>(rows[0]) ||
                std::get<3>(row) != std::get<3>(rows[0]))
                same = false;
        }
        ok = ok && same;
        std::printf("GATED3_MATRIX %s\n", (same && ok) ? "PASS" : "FAIL");
    }
    std::fflush(stdout);
    _exit(ok ? 0 : 1);
}

// raft_branch3.cpp — 3-node shared-clock Raft multiverse: savevm before a
// leader crash, then replay branch A (no fault) and branch B (fault) from the
// same checkpoint (ported from cluster/raft/raft_clock_branch3.py).
#include "raft_host.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace wbu;
using namespace rafthost;

namespace {

std::string root_dir() { return dir_name(exe_dir()); }  // cluster/ from cluster/bin

struct Opts {
    std::string out = "/tmp/raftbranch/run";
    int nodes = 3;
    std::string kernel, initrd, qemu;
    i64 seed = 7;
    int n = 20;
    int fault_k = 8;
    i64 slice_ms = 20;
    i64 max_virtual_ms = 12000;
    int shift = 0;
    int port_base = 16421;
    std::string expect_a, expect_b;
    int runs = 1;
};

using Triple = std::tuple<std::string, std::string, std::string>;
using ResultMap = std::map<std::string, std::string>;

int result_count(const std::string& console) {
    int n = 0;
    for (auto& l : split_lines(read_text(console)))
        if (l.find("RAFT_RESULT") != std::string::npos) n++;
    return n;
}

bool read_last_result(const std::string& console, ResultMap& out) {
    auto lines = split_lines(read_text(console));
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (it->find("RAFT_RESULT") == std::string::npos) continue;
        ResultMap m;
        for (auto& t : split_ws(*it)) {
            auto eq = t.find('=');
            if (eq != std::string::npos) m[t.substr(0, eq)] = t.substr(eq + 1);
        }
        out = m;
        return true;
    }
    return false;
}

bool settle(const std::vector<Guest>& qs, const std::vector<int>& active,
            const std::map<int, int>* base = nullptr) {
    for (int i : active) {
        int n = result_count(qs[i].console);
        if (base && n <= (base->count(i) ? base->at(i) : 0)) return false;
        if (n == 0) return false;
    }
    return true;
}

struct BranchResult {
    bool ok = false;
    std::set<Triple> A, B;
};

BranchResult run_once(const Opts& o) {
    BranchResult res;
    make_dirs(o.out);
    int n = o.nodes;
    std::vector<int> ports;
    for (int i = 0; i < n; i++) ports.push_back(o.port_base + i);
    TcpRelay relay;
    relay.listen_on(ports);
    std::vector<Guest> qs(n);
    for (int gid = 0; gid < n; gid++) {
        std::string append = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 branch=1 nodes=" +
                             std::to_string(n) + " fault_k=" + std::to_string(o.fault_k) + " id=" +
                             std::to_string(gid) + " ip=10.0.0." + std::to_string(gid + 1) +
                             " seed=" + std::to_string(o.seed) + " n=" + std::to_string(o.n);
        spawn_guest(qs[gid], gid, o.out, o.qemu, o.kernel, o.initrd, o.port_base, n, append, o.shift, true,
                    "rcb");
    }
    relay.start();
    for (int i = 0; i < n; i++) {
        if (!qs[i].qmp.open(qs[i].qmp_path) || !qs[i].serial.open(qs[i].ser_path)) {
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
    std::string phase = "pre";
    bool snap_ok = false;
    std::map<int, ResultMap> branchA, branchB;
    std::map<int, int> base_counts;
    int killed = -1;
    double t0 = wall_s();
    while (D < max_ns) {
        std::vector<int> active;
        for (int i = 0; i < n; i++)
            if (!qs[i].dead) active.push_back(i);
        if (phase == "A" && !active.empty() && settle(qs, active)) {
            for (int i : active) {
                ResultMap m;
                if (read_last_result(qs[i].console, m)) branchA[i] = m;
                base_counts[i] = result_count(qs[i].console);
            }
            for (auto& g : qs) g.qmp.hmp("loadvm cp1");
            for (auto& g : qs) {
                Json c = Json::object();
                c.set("cmd", Json::string("fault"));
                c.set("crash", Json::boolean(true));
                g.serial.send(c);
            }
            phase = "B";
            killed = -1;
            std::printf("BRANCH_ROLLBACK virtual_ms=%lld wall_s=%.2f\n", (long long)(D / 1000000),
                        wall_s() - t0);
            std::fflush(stdout);
        } else if (phase == "B" && !active.empty() && settle(qs, active, &base_counts)) {
            for (int i : active) {
                ResultMap m;
                if (read_last_result(qs[i].console, m)) branchB[i] = m;
            }
            break;
        }
        if (phase == "pre") {
            std::string marker = "set k" + std::to_string(o.fault_k - 1) + " ";
            bool hit = false, caught_up = true;
            for (int i : active) {
                std::string t = read_text(qs[i].console);
                if (t.find("FAULT_READY") != std::string::npos) hit = true;
                if (t.find(marker) == std::string::npos) caught_up = false;
            }
            if (hit && caught_up) {
                for (auto& g : qs) {
                    std::string out = g.qmp.hmp("savevm cp1");
                    if (out.find("error") != std::string::npos || out.find("Error") != std::string::npos)
                        std::printf("SNAPSHOT_ERR id=%d %s\n", g.id, out.c_str());
                }
                for (auto& g : qs) {
                    Json c = Json::object();
                    c.set("cmd", Json::string("fault"));
                    c.set("crash", Json::boolean(false));
                    g.serial.send(c);
                }
                phase = "A";
                snap_ok = true;
                std::printf("BRANCH_SNAPSHOT virtual_ms=%lld wall_s=%.2f\n", (long long)(D / 1000000),
                            wall_s() - t0);
                std::fflush(stdout);
            }
        }
        if (phase == "B" && killed < 0) {
            for (int i : active) {
                if (read_text(qs[i].console).find("FAULT_SHUTDOWN") != std::string::npos) {
                    qs[i].dead = true;
                    killed = i;
                    std::printf("BRANCH_CRASH_FROZEN id=%d virtual_ms=%lld wall_s=%.2f\n", i,
                                (long long)(D / 1000000), wall_s() - t0);
                    std::fflush(stdout);
                    break;
                }
            }
            active.clear();
            for (int i = 0; i < n; i++)
                if (!qs[i].dead) active.push_back(i);
        }
        D += slice_ns;
        for (int i : active) {
            qs[i].qmp.simple("cont");
            Json c = Json::object();
            c.set("cmd", Json::string("runto"));
            c.set("target", Json::integer(qs[i].base + D));
            qs[i].serial.send(c);
        }
        std::vector<std::thread> ts;
        for (int i : active) {
            ts.emplace_back([&qs, i]() {
                while (true) {
                    Json r;
                    if (!qs[i].serial.recv(r)) return;
                    if (r.at("type").str_or("") == "done") {
                        qs[i].qmp.simple("stop");
                        return;
                    }
                }
            });
        }
        for (auto& t : ts) t.join();
    }
    double wall = wall_s() - t0;
    std::printf("BRANCH wall_s=%.2f virtual_ms_reached=%lld snapshot=%s killed=%d\n", wall,
                (long long)(D / 1000000), snap_ok ? "True" : "False", killed);
    for (auto& kv : branchA) res.A.insert({kv.second["cmd_hash"], kv.second["log_hash"], kv.second["state_hash"]});
    for (auto& kv : branchB) res.B.insert({kv.second["cmd_hash"], kv.second["log_hash"], kv.second["state_hash"]});
    bool ok = snap_ok && (int)branchA.size() == n && (int)branchB.size() == n - (killed >= 0 ? 1 : 0);
    if (ok) {
        ok = res.A.size() == 1 && res.B.size() == 1;
        if (ok) {
            auto a = *res.A.begin();
            auto b = *res.B.begin();
            std::printf("BRANCH_A %s %s %s\n", std::get<0>(a).c_str(), std::get<1>(a).c_str(),
                        std::get<2>(a).c_str());
            std::printf("BRANCH_B %s %s %s\n", std::get<0>(b).c_str(), std::get<1>(b).c_str(),
                        std::get<2>(b).c_str());
        }
    }
    std::printf("BRANCH_RESULT %s branchA=%zu branchB=%zu\n", ok ? "PASS" : "FAIL", branchA.size(),
                branchB.size());
    std::fflush(stdout);
    res.ok = ok;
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
    if (!path_exists(o.kernel) && home) o.kernel = std::string(home) + "/.capy/work/detsim-lf/vmlinuz-virt";
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--out") o.out = val();
        else if (a == "--nodes") o.nodes = std::atoi(val().c_str());
        else if (a == "--kernel") o.kernel = val();
        else if (a == "--initrd") o.initrd = val();
        else if (a == "--qemu") o.qemu = val();
        else if (a == "--seed") o.seed = std::atoll(val().c_str());
        else if (a == "--n") o.n = std::atoi(val().c_str());
        else if (a == "--fault-k") o.fault_k = std::atoi(val().c_str());
        else if (a == "--slice-ms") o.slice_ms = std::atoll(val().c_str());
        else if (a == "--max-virtual-ms") o.max_virtual_ms = std::atoll(val().c_str());
        else if (a == "--shift") o.shift = std::atoi(val().c_str());
        else if (a == "--port-base") o.port_base = std::atoi(val().c_str());
        else if (a == "--expect-a") o.expect_a = val();
        else if (a == "--expect-b") o.expect_b = val();
        else if (a == "--runs") o.runs = std::atoi(val().c_str());
    }
    bool ok = true;
    std::vector<std::pair<bool, std::pair<std::set<Triple>, std::set<Triple>>>> rows;
    std::string base_out = o.out;
    std::set<Triple> exp_a, exp_b;
    if (!o.expect_a.empty()) {
        auto p = split(o.expect_a, ',');
        if (p.size() >= 3) exp_a.insert({p[0], p[1], p[2]});
    }
    if (!o.expect_b.empty()) {
        auto p = split(o.expect_b, ',');
        if (p.size() >= 3) exp_b.insert({p[0], p[1], p[2]});
    }
    for (int i = 0; i < o.runs; i++) {
        Opts oo = o;
        oo.out = base_out + "/run" + std::to_string(i);
        oo.port_base = o.port_base + i * 10;
        BranchResult r = run_once(oo);
        if (!r.ok) {
            ok = false;
            rows.push_back({false, {r.A, r.B}});
            continue;
        }
        rows.push_back({true, {r.A, r.B}});
        if (!exp_a.empty() && r.A != exp_a) {
            std::printf("BRANCH_EXPECT FAIL run=%d A got=%zu want=%zu\n", i, r.A.size(), exp_a.size());
            ok = false;
        }
        if (!exp_b.empty() && r.B != exp_b) {
            std::printf("BRANCH_EXPECT FAIL run=%d B got=%zu want=%zu\n", i, r.B.size(), exp_b.size());
            ok = false;
        }
    }
    if (o.runs > 1) {
        bool same = rows[0].first && !rows[0].second.first.empty() && !rows[0].second.second.empty();
        for (auto& r : rows)
            if (!r.first || r.second.first != rows[0].second.first || r.second.second != rows[0].second.second)
                same = false;
        ok = ok && same;
        std::printf("BRANCH_MATRIX %s\n", ok ? "PASS" : "FAIL");
    }
    std::fflush(stdout);
    if (!ok) _exit(1);
    if (!exp_a.empty() && !exp_b.empty()) std::printf("BRANCH_EXPECT PASS\n");
    _exit(0);
}

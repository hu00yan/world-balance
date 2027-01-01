// verify.cpp — run sim and QEMU lockstep twice with the same seed and compare
// every node hash (ported from cluster/scripts/verify.py).
#include "../../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::map<int, std::string> parse_hashes(const std::string& text) {
    std::map<int, std::string> out;
    for (const auto& line : split_lines(text)) {
        if (line.find("NODE_HASH") == std::string::npos) continue;
        auto toks = split_ws(line);
        int node = -1;
        std::string hash;
        for (auto& t : toks) {
            if (starts_with(t, "node=")) node = std::atoi(t.substr(5).c_str());
            else if (starts_with(t, "fnv1a=")) hash = t.substr(6);
        }
        if (node >= 0 && !hash.empty()) out[node] = hash;
    }
    return out;
}

std::string find_fnv(const std::string& line) {
    auto p = line.find("fnv1a=");
    if (p == std::string::npos) return "";
    p += 6;
    size_t e = p;
    while (e < line.size() && std::isxdigit((unsigned char)line[e])) e++;
    return line.substr(p, e - p);
}

int find_node(const std::string& line) {
    auto p = line.find("node=");
    if (p == std::string::npos) return -1;
    return std::atoi(line.substr(p + 5).c_str());
}

bool tail_match(const std::string& line) {
    auto p = line.rfind("match=");
    if (p == std::string::npos) return false;
    return line.compare(p + 6, 3, "YES") == 0;
}

}  // namespace

int main(int argc, char** argv) {
    int nodes = 2;
    u64 seed = 7;
    i64 end_ms = 10;
    std::string out_rel = "out/verify";
    std::string kernel;
    const char* wbk = std::getenv("WB_KERNEL");
    int fault_node = -1, fault_pct = 100;
    i64 fault_from = 0, fault_to = 0;
    int tt_step = -1;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--nodes") nodes = std::atoi(val().c_str());
        else if (a == "--seed") seed = std::strtoull(val().c_str(), nullptr, 10);
        else if (a == "--end-ms") end_ms = std::atoll(val().c_str());
        else if (a == "--out") out_rel = val();
        else if (a == "--kernel") kernel = val();
        else if (a == "--fault-node") fault_node = std::atoi(val().c_str());
        else if (a == "--fault-pct") fault_pct = std::atoi(val().c_str());
        else if (a == "--fault-from-ms") fault_from = std::atoll(val().c_str());
        else if (a == "--fault-to-ms") fault_to = std::atoll(val().c_str());
        else if (a == "--time-travel-step") tt_step = std::atoi(val().c_str());
    }
    std::string root = dir_name(exe_dir());  // cluster/
    if (kernel.empty() && wbk && *wbk) kernel = wbk;
    if (kernel.empty()) kernel = root + "/.cache/vmlinuz-virt";
    std::string out = join_path(root, out_rel);
    make_dirs(out);
    std::vector<std::string> fault;
    if (fault_node >= 0) {
        fault = {"--fault-node", std::to_string(fault_node), "--fault-pct", std::to_string(fault_pct),
                 "--fault-from-ms", std::to_string(fault_from), "--fault-to-ms", std::to_string(fault_to)};
    }
    std::map<int, std::string> sim[2], qemu[2];
    for (int t = 0; t < 2; t++) {
        std::string tag = t == 0 ? "a" : "b";
        std::string sim_out, q_out;
        std::vector<std::string> sim_cmd = {root + "/bin/multid", "sim", "--nodes", std::to_string(nodes),
                                            "--seed", std::to_string(seed), "--end-ms", std::to_string(end_ms),
                                            "--out", out + "/sim_" + tag};
        for (auto& f : fault) sim_cmd.push_back(f);
        int rc = run_capture(sim_cmd, sim_out, root);
        write_file(out + "/sim_" + tag + ".log", sim_out);
        if (rc != 0) {
            std::printf("%s\n", sim_out.c_str());
            std::printf("command failed: multid sim\n");
            return 1;
        }
        sim[t] = parse_hashes(sim_out);
        std::vector<std::string> q_cmd = {root + "/bin/coord_qemu", "--nodes", std::to_string(nodes),
                                          "--seed", std::to_string(seed), "--end-ms", std::to_string(end_ms),
                                          "--out", out + "/qemu_" + tag, "--kernel", kernel};
        for (auto& f : fault) q_cmd.push_back(f);
        rc = run_capture(q_cmd, q_out, root);
        write_file(out + "/qemu_" + tag + ".log", q_out);
        if (rc != 0) {
            std::printf("%s\n", q_out.c_str());
            std::printf("command failed: coord_qemu\n");
            return 1;
        }
        qemu[t] = parse_hashes(q_out);
    }
    bool ok = true;
    for (int i = 0; i < nodes; i++) {
        auto get = [](std::map<int, std::string>& m, int k) -> std::string {
            auto it = m.find(k);
            return it == m.end() ? "" : it->second;
        };
        std::string s1 = get(sim[0], i), s2 = get(sim[1], i), q1 = get(qemu[0], i), q2 = get(qemu[1], i);
        bool eq = !s1.empty() && s1 == s2 && s1 == q1 && s1 == q2;
        std::printf("node=%d sim1=%s sim2=%s qemu1=%s qemu2=%s match=%s\n", i, s1.c_str(), s2.c_str(),
                    q1.c_str(), q2.c_str(), eq ? "YES" : "NO");
        ok = ok && eq;
    }
    if (tt_step >= 0) {
        std::string tt_out_dir = out + "/qemu_tt";
        std::string tt_txt;
        std::vector<std::string> tt_cmd = {root + "/bin/coord_qemu", "--nodes", std::to_string(nodes),
                                           "--seed", std::to_string(seed), "--end-ms", std::to_string(end_ms),
                                           "--out", tt_out_dir, "--snapshot-step", std::to_string(tt_step),
                                           "--kernel", kernel};
        for (auto& f : fault) tt_cmd.push_back(f);
        int rc = run_capture(tt_cmd, tt_txt, root);
        write_file(out + "/qemu_tt.log", tt_txt);
        if (rc != 0) {
            std::printf("%s\n", tt_txt.c_str());
            std::printf("command failed: coord_qemu (time travel)\n");
            return 1;
        }
        struct TT { std::string a, b, m; };
        std::map<int, TT> tt;
        for (const auto& line : split_lines(tt_txt)) {
            if (!starts_with(line, "TIME_TRAVEL ")) continue;
            auto toks = split_ws(line);
            int node = -1;
            std::string a, b, m;
            for (auto& t : toks) {
                if (starts_with(t, "node=")) node = std::atoi(t.substr(5).c_str());
                else if (starts_with(t, "branchA=")) a = t.substr(8);
                else if (starts_with(t, "branchB=")) b = t.substr(8);
                else if (starts_with(t, "match=")) m = t.substr(6);
            }
            if (node >= 0) tt[node] = TT{a, b, m};
        }
        bool tt_ok = true;
        for (int i = 0; i < nodes; i++) {
            auto it = tt.find(i);
            std::string a = it == tt.end() ? "" : it->second.a;
            std::string b = it == tt.end() ? "" : it->second.b;
            std::string m = it == tt.end() ? "NO" : it->second.m;
            auto bit = sim[0].find(i);
            std::string base = bit == sim[0].end() ? "" : bit->second;
            bool eq = !a.empty() && a == b && a == base && m == "YES";
            std::printf("time_travel node=%d branchA=%s branchB=%s straight=%s match=%s\n", i, a.c_str(),
                        b.c_str(), base.c_str(), eq ? "YES" : "NO");
            tt_ok = tt_ok && eq;
        }
        std::printf("TIME_TRAVEL: %s\n", tt_ok ? "PASS" : "FAIL");
        ok = ok && tt_ok;
    }
    std::printf("RESULT: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

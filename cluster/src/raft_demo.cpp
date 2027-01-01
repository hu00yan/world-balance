// raft_demo.cpp — one-command demo of the 3-node Raft determinism matrix
// (ported from cluster/raft/raft_demo.py): no-fault arm, leader crash at k8,
// and multiverse savevm/loadvm branch replay.
#include "../../tools/wb_util.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() { return dir_name(dir_name(exe_dir())); }  // repo root from cluster/bin

double wall_s_of() {
    static auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

using Row = std::tuple<std::string, std::string, std::string>;

std::vector<Row> rows_from(const std::string& text, const std::string& prefix) {
    std::vector<Row> out;
    for (auto& line : split_lines(text)) {
        if (!starts_with(line, prefix)) continue;
        Row r;
        for (auto& t : split_ws(line)) {
            if (starts_with(t, "cmd_hash=")) std::get<0>(r) = t.substr(9);
            if (starts_with(t, "log_hash=")) std::get<1>(r) = t.substr(9);
            if (starts_with(t, "state_hash=")) std::get<2>(r) = t.substr(11);
        }
        if (!std::get<0>(r).empty()) out.push_back(r);
    }
    return out;
}

std::vector<Row> rows_branch(const std::string& text, const std::string& prefix) {
    std::vector<Row> out;
    for (auto& line : split_lines(text)) {
        if (!starts_with(line, prefix + " ")) continue;
        auto parts = split_ws(line);
        if (parts.size() >= 4) out.push_back({parts[1], parts[2], parts[3]});
    }
    return out;
}

std::optional<Row> uniq(const std::vector<Row>& rows) {
    if (rows.empty()) return std::nullopt;
    std::set<Row> s(rows.begin(), rows.end());
    if (s.size() != 1) return std::nullopt;
    return *s.begin();
}

void print_row(const std::optional<Row>& v) {
    if (!v)
        std::printf("FAIL");
    else
        std::printf("%s %s %s", std::get<0>(*v).c_str(), std::get<1>(*v).c_str(), std::get<2>(*v).c_str());
}

}  // namespace

int main(int argc, char** argv) {
    int runs = 4;
    std::string kernel, out = "/tmp/raft-demo";
    i64 slice_ms = 20;
    i64 max_virtual_ms = 12000;
    std::string root = root_dir();
    const char* wbk = std::getenv("WB_KERNEL");
    if (wbk && *wbk) kernel = wbk;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--runs") runs = std::atoi(val().c_str());
        else if (a == "--kernel") kernel = val();
        else if (a == "--out") out = val();
        else if (a == "--slice-ms") slice_ms = std::atoll(val().c_str());
        else if (a == "--max-virtual-ms") max_virtual_ms = std::atoll(val().c_str());
    }
    if (kernel.empty()) kernel = root + "/cluster/.cache/vmlinuz-virt";
    std::string rootrel = dir_name(dir_name(exe_dir()));
    const char* wbk2 = std::getenv("WB_KERNEL");
    if (kernel.empty() && wbk2) kernel = wbk2;
    std::string exp_nofault[3] = {"13bf853ff64d96b6", "9e490feaa16bbdf2", "a8a2ea79068cdb4e"};
    std::string exp_crash[3] = {"4e543caff6c6ff3f", "9bc848d8f8aa111d", "a8a2ea79068cdb4e"};
    std::string expect_a = exp_nofault[0] + "," + exp_nofault[1] + "," + exp_nofault[2];
    std::string expect_b = exp_crash[0] + "," + exp_crash[1] + "," + exp_crash[2];
    make_dirs(out);
    double t0 = wall_s_of();
    std::string coord3 = root + "/cluster/bin/raft_coord3";
    std::string branch3 = root + "/cluster/bin/raft_branch3";
    std::vector<std::string> common = {"--nodes", "3", "--runs", std::to_string(runs), "--slice-ms",
                                       std::to_string(slice_ms), "--max-virtual-ms",
                                       std::to_string(max_virtual_ms), "--kernel", kernel};
    std::vector<Row> nofault_rows, crash_rows, ba_rows, bb_rows;
    bool ok = true;

    auto run_job = [&](const std::string& label, const std::vector<std::string>& cmd,
                       const std::string& logname) -> std::string {
        std::printf("\n=== %s ===\n", label.c_str());
        std::fflush(stdout);
        std::string output;
        int rc = run_capture(cmd, output);
        std::printf("%s", output.c_str());
        std::fflush(stdout);
        write_file(out + "/" + logname + ".log", output);
        if (rc != 0) ok = false;
        return output;
    };

    {
        std::vector<std::string> cmd = {coord3};
        for (auto& c : common) cmd.push_back(c);
        cmd.push_back("--out");
        cmd.push_back(out + "/nofault");
        std::string txt = run_job("no-fault baseline", cmd, "no-fault_baseline");
        nofault_rows = rows_from(txt, "RAFT3_MATRIX ");
    }
    {
        std::vector<std::string> cmd = {coord3};
        for (auto& c : common) cmd.push_back(c);
        cmd.push_back("--fault");
        cmd.push_back("--fault-k");
        cmd.push_back("8");
        cmd.push_back("--out");
        cmd.push_back(out + "/crash");
        std::string txt = run_job("leader crash at k8", cmd, "leader_crash_at_k8");
        crash_rows = rows_from(txt, "RAFT3_MATRIX ");
    }
    {
        std::vector<std::string> cmd = {branch3};
        for (auto& c : common) cmd.push_back(c);
        cmd.push_back("--out");
        cmd.push_back(out + "/branch");
        cmd.push_back("--expect-a");
        cmd.push_back(expect_a);
        cmd.push_back("--expect-b");
        cmd.push_back(expect_b);
        std::string txt = run_job("multiverse branch", cmd, "multiverse_branch");
        ba_rows = rows_branch(txt, "BRANCH_A");
        bb_rows = rows_branch(txt, "BRANCH_B");
    }
    auto nf = uniq(nofault_rows);
    auto cr = uniq(crash_rows);
    auto ba = uniq(ba_rows);
    auto bb = uniq(bb_rows);
    Row en(exp_nofault[0], exp_nofault[1], exp_nofault[2]);
    Row ec(exp_crash[0], exp_crash[1], exp_crash[2]);
    ok = ok && nf.has_value() && cr.has_value() && ba.has_value() && bb.has_value() && *nf == en &&
         *cr == ec && *ba == en && *bb == ec;
    ok = ok && (int)nofault_rows.size() == runs && (int)crash_rows.size() == runs &&
         (int)ba_rows.size() == runs && (int)bb_rows.size() == runs;
    double wall = wall_s_of() - t0;
    std::printf("\n====================================================================================================\n");
    std::printf("RAFT DEMO — 3 nodes, C++ Raft (ported from unmodified HashiCorp Raft v1.7.2), seed=7, N=20\n");
    std::printf("%-24s %4s %6s  %-18s %-18s %-18s\n", "arm", "runs", "nodes", "cmd_hash", "log_hash", "state_hash");
    struct RowOut {
        const char* name;
        const std::optional<Row>& v;
        const char* nodes;
    };
    RowOut outs[4] = {{"no-fault baseline", nf, "0,1,2"},
                      {"leader crash at k8", cr, "1,2"},
                      {"multiverse branch A", ba, "0,1,2"},
                      {"multiverse branch B", bb, "1,2"}};
    for (auto& o : outs) {
        std::printf("%-24s %4d %6s  ", o.name, runs, o.nodes);
        print_row(o.v);
        std::printf("\n");
    }
    std::printf("\nraft-demo: %s  wall=%.1fs\n", ok ? "PASS" : "FAIL", wall);
    std::printf("====================================================================================================\n");
    return ok ? 0 : 1;
}

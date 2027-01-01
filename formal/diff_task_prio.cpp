// diff_task_prio.cpp — SchedPick.lean `taskPrio` vectors vs the kernel C source
// (ported from formal/diff_task_prio.py).
#include "../tools/wb_util.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace wbu;

namespace {

const u64 OFS = 1469598103934665603ULL;
const u64 PRIME = 1099511628211ULL;
const u64 MIX = 0xFF51AFD7ED558CCDULL;

std::string root_dir() { return dir_name(dir_name(exe_dir())); }

u64 task_prio(u64 seed, const std::vector<int>& comm) {
    u64 h = (OFS ^ seed);
    for (int i = 0; i < 16; i++) {
        u64 b = i < (int)comm.size() ? (u64)(unsigned char)comm[i] : 0;
        h = (h ^ b) * PRIME;
    }
    h ^= h >> 33;
    h = h * MIX;
    h ^= h >> 33;
    return h;
}

std::vector<int> parse_comm(const std::string& s) {
    std::vector<int> out;
    for (auto& tok : split(s, ',')) {
        std::string t = trim(tok);
        if (!t.empty()) out.push_back(std::atoi(t.c_str()));
    }
    return out;
}

}  // namespace

int main() {
    std::string root = root_dir();
    std::string csrc = root + "/kernel/arm64/src/detsched2.bpf.c";
    std::string lean = root + "/formal/SchedPick.lean";
    std::string c, src;
    read_file(csrc, c);
    read_file(lean, src);
    int fails = 0;
    auto check = [&](bool cond, const std::string& what) {
        if (!cond) {
            fails++;
            std::printf("  FAIL: %s\n", what.c_str());
        }
    };
    check(contains(c, "1469598103934665603ULL"), "kernel C source: offset basis 1469598103934665603 present");
    check(contains(c, "1099511628211ULL"), "kernel C source: FNV prime 1099511628211 present");
    check(contains(c, "0xff51afd7ed558ccdULL"), "kernel C source: mixer 0xff51afd7ed558ccd present");
    check(contains(c, "h ^= h >> 33"), "kernel C source: h ^= h >> 33 shift present");
    check(contains(c, "i < 16"), "kernel C source: 16-byte comm loop present");

    // parse taskPrio theorems: theorem name : taskPrio SEED (commBytes [...]) = VALUE := by decide
    int nvecs = 0, nbuckets = 0;
    auto lines = split_lines(src);
    for (size_t i = 0; i < lines.size(); i++) {
        const std::string& l = lines[i];
        std::string joined = l;
        for (size_t k = 1; k <= 3 && i + k < lines.size(); k++) joined += " " + lines[i + k];
        if (joined.find("theorem ") != std::string::npos && joined.find("taskPrio ") != std::string::npos &&
            joined.find(":= by decide") != std::string::npos) {
            auto tp = joined.find("taskPrio ");
            std::string rest = joined.substr(tp + 9);
            auto cp = rest.find("commBytes");
            if (cp == std::string::npos) continue;
            std::string seed_s = trim(rest.substr(0, cp));
            auto lb = rest.find('[', cp);
            auto rb = rest.find(']', lb);
            if (lb == std::string::npos || rb == std::string::npos) continue;
            auto comm = parse_comm(rest.substr(lb + 1, rb - lb - 1));
            auto eq = rest.find('=', rb);
            if (eq == std::string::npos || eq >= rest.size()) continue;
            std::string after = trim(rest.substr(eq + 1));
            auto atoks = split_ws(after);
            if (atoks.empty()) continue;
            u64 val = std::strtoull(atoks[0].c_str(), nullptr, 10);
            u64 seed = std::strtoull(seed_s.c_str(), nullptr, 10);
            u64 want = task_prio(seed, comm);
            check(val == want, "taskPrio vector == C++ recomputation");
            check((val & 3) == (want & 3), "bucket consistent");
            nvecs++;
        }
        if (joined.find("theorem ") != std::string::npos && joined.find("prioBucket ") != std::string::npos) {
            auto tp = joined.find("prioBucket ");
            std::string rest = joined.substr(tp + 11);
            auto cp = rest.find("commBytes");
            if (cp == std::string::npos) continue;
            std::string seed_s = trim(rest.substr(0, cp));
            auto lb = rest.find('[', cp);
            auto rb = rest.find(']', lb);
            if (lb == std::string::npos || rb == std::string::npos) continue;
            auto comm = parse_comm(rest.substr(lb + 1, rb - lb - 1));
            auto eq = rest.find('=', rb);
            if (eq == std::string::npos || eq >= rest.size()) continue;
            std::string after = trim(rest.substr(eq + 1));
            auto atoks = split_ws(after);
            if (atoks.empty()) continue;
            u64 val = std::strtoull(atoks[0].c_str(), nullptr, 10);
            u64 seed = std::strtoull(seed_s.c_str(), nullptr, 10);
            u64 want = task_prio(seed, comm) & 3;
            check(val == want, "prioBucket vector == task_prio & 3");
            nbuckets++;
        }
    }
    check(nvecs >= 5, "SchedPick.lean: pinned taskPrio vectors present (found " + std::to_string(nvecs) + ")");
    check(nbuckets >= 3, "SchedPick.lean: pinned prioBucket vectors present");
    if (fails) {
        std::printf("diff_task_prio: %d mismatch(es)\n", fails);
        return 1;
    }
    std::printf("diff_task_prio: OK (%d prio vectors, %d bucket vectors == kernel C constants)\n", nvecs,
                nbuckets);
    return 0;
}

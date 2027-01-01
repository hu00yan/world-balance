// diff_cov_table.cpp — the empirical literals in Cov.lean vs
// covloop/README.md (ported from formal/diff_cov_table.py).
#include "../tools/wb_util.hpp"
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace wbu;

namespace {

int fails = 0;
void check(bool cond, const std::string& what) {
    if (!cond) {
        fails++;
        std::printf("  FAIL: %s\n", what.c_str());
    }
}

std::vector<long long> lean_list(const std::string& src, const std::string& name) {
    std::string key = "def " + name + " : List Nat := [";
    auto p = src.find(key);
    if (p == std::string::npos) {
        std::printf("Cov.lean: list literal %s not found\n", name.c_str());
        std::exit(1);
    }
    auto e = src.find(']', p);
    std::string body = src.substr(p + key.size(), e - p - key.size());
    std::vector<long long> out;
    for (auto& tok : split(body, ',')) {
        std::string t = trim(tok);
        while (!t.empty() && t.back() == ' ')
            t.pop_back();
        if (!t.empty()) out.push_back(std::atoll(t.c_str()));
    }
    return out;
}

long long lean_nat(const std::string& src, const std::string& name) {
    std::string key = "def " + name + " : Nat := ";
    auto p = src.find(key);
    if (p == std::string::npos) {
        std::printf("Cov.lean: nat literal %s not found\n", name.c_str());
        std::exit(1);
    }
    return std::atoll(src.substr(p + key.size()).c_str());
}

bool parse_traj(const std::string& text, const std::string& arm, std::vector<long long>& iters,
                std::vector<long long>& vals) {
    std::string key = "- " + arm + ":";
    auto p = text.find(key);
    if (p == std::string::npos) return false;
    auto e = text.find('\n', p);
    std::string line = text.substr(p + key.size(), e == std::string::npos ? e : e - p - key.size());
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && !std::isdigit((unsigned char)line[i])) i++;
        if (i >= line.size()) break;
        size_t a = i;
        while (i < line.size() && std::isdigit((unsigned char)line[i])) i++;
        long long k = std::atoll(line.substr(a, i - a).c_str());
        if (i >= line.size() || line[i] != ':') continue;
        i++;
        size_t b = i;
        while (i < line.size() && (std::isdigit((unsigned char)line[i]) || line[i] == '.')) i++;
        double v = std::atof(line.substr(b, i - b).c_str());
        iters.push_back(k);
        vals.push_back((long long)std::llround(v * 10));
    }
    return true;
}

}  // namespace

int main() {
    std::string root = dir_name(dir_name(exe_dir()));
    std::string readme, lean;
    if (!read_file(root + "/covloop/README.md", readme)) {
        std::printf("cannot read covloop/README.md\n");
        return 1;
    }
    read_file(root + "/formal/Cov.lean", lean);
    std::string marker = "### Result (2000 iterations x 5 reps, same budget/RNG seeds)";
    auto cut = readme.find(marker);
    check(cut != std::string::npos, "README: §6 result block marker");
    std::string text = cut != std::string::npos ? readme.substr(cut) : readme;
    std::vector<long long> iters_blind, vblind, iters_cov, vcov, iters_covbh, vcovbh;
    check(parse_traj(text, "blind", iters_blind, vblind), "README: trajectory line for blind");
    check(parse_traj(text, "cov", iters_cov, vcov), "README: trajectory line for cov");
    check(parse_traj(text, "covbh", iters_covbh, vcovbh), "README: trajectory line for covbh");
    check(iters_blind == iters_cov && iters_blind == iters_covbh, "README: same iter marks");
    check(lean_list(lean, "empIters") == iters_blind, "Cov.lean empIters == README");
    check(lean_list(lean, "empTrajBlind") == vblind, "Cov.lean empTrajBlind == README");
    check(lean_list(lean, "empTrajCovbh") == vcovbh, "Cov.lean empTrajCovbh == README");
    // §7 covbh row: pick the line that carries "(N in all K reps)"
    auto find_row = [&](const std::string& arm) -> std::string {
        for (auto& l : split_lines(text)) {
            if (starts_with(trim(l), "| " + arm + " |") && l.find(" in all ") != std::string::npos) return l;
        }
        return "";
    };
    std::string covbh_row = find_row("covbh");
    if (!covbh_row.empty()) {
        auto cells = split(covbh_row.substr(1), '|');
        // cells: [" covbh ", " 38 (38 in all 5 reps) ", " 13.0 (12,11,14,13,15) "]
        if (cells.size() >= 3) {
            std::string c1 = trim(cells[1]);
            auto lp = c1.find('('), rp = c1.find(')');
            int covbh_id = std::atoi(c1.c_str());
            int rep_id = std::atoi(c1.substr(lp + 1).c_str());
            int rep_n = 0;
            auto iw = c1.rfind("all ");
            if (iw != std::string::npos) rep_n = std::atoi(c1.substr(iw + 4).c_str());
            check(covbh_id == rep_id, "README: covbh id constant across reps");
            std::vector<long long> want(rep_n, covbh_id);
            std::vector<long long> got_ids = lean_list(lean, "empCovbhIds");
            check(got_ids == want, "Cov.lean empCovbhIds == README (got " + std::to_string(got_ids.size()) + " want " + std::to_string(want.size()) + ")");
            std::string behav = trim(cells[2]);
            auto blp = behav.find('('), brp = behav.find(')');
            if (blp != std::string::npos && brp != std::string::npos) {
                double mean = std::atof(behav.substr(0, blp).c_str());
                std::vector<long long> reps;
                for (auto& t : split(behav.substr(blp + 1, brp - blp - 1), ','))
                    reps.push_back(std::atoll(trim(t).c_str()));
                check((int)reps.size() == rep_n, "README: covbh behaviour rep count");
                double s = 0;
                for (auto r : reps) s += r;
                check(std::fabs(s / reps.size() - mean) < 1e-9, "README: covbh behaviour mean");
                check(lean_list(lean, "empCovbhBehav") == reps, "Cov.lean empCovbhBehav == README");
            }
        }
    } else check(false, "README: covbh terminal row");
    std::string blind_row = find_row("blind");
    if (!blind_row.empty()) {
        auto cells = split(blind_row.substr(1), '|');
        if (cells.size() >= 3) {
            std::string c1 = trim(cells[1]);
            auto lp = c1.find('(');
            int blind_id = std::atoi(c1.c_str());
            int rep_id = std::atoi(c1.substr(lp + 1).c_str());
            int rep_n = 0;
            auto iw = c1.rfind("all ");
            if (iw != std::string::npos) rep_n = std::atoi(c1.substr(iw + 4).c_str());
            check(blind_id == rep_id, "README: blind id constant across reps");
            std::vector<long long> want(rep_n, blind_id);
            check(lean_list(lean, "empBlindIds") == want, "Cov.lean empBlindIds == README");
            double mean = std::atof(trim(cells[2]).c_str());
            check(lean_nat(lean, "empBlindBehavX10") == (long long)std::llround(mean * 10),
                  "Cov.lean empBlindBehavX10 == README");
        }
    } else check(false, "README: blind terminal row");
    if (fails) {
        std::printf("diff_cov_table: %d mismatch(es)\n", fails);
        return 1;
    }
    std::printf("diff_cov_table: OK (Cov.lean literals == covloop/README.md §6-7)\n");
    return 0;
}

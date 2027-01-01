// analyze.cpp — summarize covloop results JSON (ported from covloop/src/analyze.py).
#include "../../tools/wb_util.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace wbu;

namespace {
double mean(const std::vector<double>& v) {
    if (v.empty()) return 0;
    double s = 0;
    for (double x : v) s += x;
    return s / v.size();
}
double pstdev(const std::vector<double>& v) {
    if (v.empty()) return 0;
    double m = mean(v), s = 0;
    for (double x : v) s += (x - m) * (x - m);
    return std::sqrt(s / v.size());
}
std::string vec_str(const std::vector<long long>& v) {
    std::string s = "[";
    for (size_t i = 0; i < v.size(); i++) {
        if (i) s += ", ";
        s += std::to_string(v[i]);
    }
    return s + "]";
}
}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    for (int i = 1; i < argc; i++) files.push_back(argv[i]);
    if (files.empty()) files = {"results_vm.json", "r2000.json"};
    for (auto& fn : files) {
        std::string text;
        if (!read_file(fn, text)) {
            std::printf("cannot read %s\n", fn.c_str());
            return 1;
        }
        Json d;
        if (!json_parse(text, d)) {
            std::printf("bad json %s\n", fn.c_str());
            return 1;
        }
        const Json& res = d.at("results");
        std::string label = d.at("target").is_str() ? d.at("target").str : fn;
        std::printf("== %s iters %lld reps %lld init_blocks %lld\n", label.c_str(),
                    (long long)d.at("iters").i64_or(0), (long long)d.at("reps").i64_or(0),
                    (long long)d.at("init_blocks").i64_or(0));
        std::vector<std::string> arms;
        for (const auto& r : res.arr) {
            std::string a = r.at("arm").str_or("");
            if (a.empty()) continue;
            if (std::find(arms.begin(), arms.end(), a) == arms.end()) arms.push_back(a);
        }
        std::sort(arms.begin(), arms.end());
        for (auto& arm : arms) {
            std::vector<double> fb, bh;
            std::vector<long long> fbi;
            for (const auto& r : res.arr) {
                if (r.at("arm").str_or("") != arm) continue;
                fb.push_back((double)r.at("final_blocks").i64_or(0));
                fbi.push_back(r.at("final_blocks").i64_or(0));
                bh.push_back((double)r.at("behaviors").i64_or(0));
            }
            std::printf("  %-8s blocks mean=%.1f sd=%.1f vals=%s | behaviors mean=%.0f\n", arm.c_str(),
                        mean(fb), pstdev(fb), vec_str(fbi).c_str(), mean(bh));
        }
        std::vector<int> cps = {10, 25, 50, 100, 200, 500, 1000, 2000};
        for (auto& arm : arms) {
            std::string row;
            for (int cp : cps) {
                if (cp > d.at("iters").i64_or(0)) continue;
                std::vector<double> vals;
                for (const auto& r : res.arr) {
                    if (r.at("arm").str_or("") != arm) continue;
                    const Json& tr = r.at("trace");
                    if ((int)tr.arr.size() > cp) vals.push_back((double)tr.arr[(size_t)cp].at("blocks").i64_or(0));
                }
                if (!row.empty()) row += ", ";
                row += std::to_string(mean(vals));
            }
            std::printf("  traj %-8s: [%s]\n", arm.c_str(), row.c_str());
        }
        const Json* cov0 = nullptr;
        for (const auto& r : res.arr)
            if (r.at("arm").str_or("") == "cov") { cov0 = &r; break; }
        if (cov0) {
            int newits = 0, accepted = 0, newbh = 0;
            const Json& tr = cov0->at("trace");
            for (const auto& t : tr.arr) {
                if (t.at("new_blocks").i64_or(0) > 0) newits++;
                if (t.at("accepted").bool_or(false)) accepted++;
                if (t.at("bh_new").bool_or(false)) newbh++;
            }
            long long total = cov0->at("iters").i64_or(0) + 1;
            long long rep = total - newbh;
            std::printf("  cov rep0: newcov_iters=%d accepted=%d new_behavior_iters=%d / %lld\n", newits,
                        accepted, newbh, total);
            std::printf("  cov rep0: repeated_behavior_iters=%lld (%.1f%%)\n", rep,
                        100.0 * rep / total);
        }
        for (auto& arm : {"blind", "mixcand"}) {
            for (const auto& r : res.arr) {
                if (r.at("arm").str_or("") != arm) continue;
                int newbh = 0;
                for (const auto& t : r.at("trace").arr)
                    if (t.at("bh_new").bool_or(false)) newbh++;
                long long total = r.at("iters").i64_or(0) + 1;
                std::printf("  %s rep0: distinct_behaviors=%d repeated=%.1f%%\n", arm, newbh,
                            100.0 * (total - newbh) / total);
                break;
            }
        }
    }
    return 0;
}

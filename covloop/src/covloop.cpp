// covloop.cpp — detsim-F coverage-guided exploration loop (ported from
// covloop/src/covloop.py). seed bytes -> deterministic workload -> DynamoRIO
// drcov basic-block coverage -> keep seed if it adds new blocks -> mutate.
#include "../../tools/wb_util.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::string home_path(const std::string& rel) { return home_dir() + "/" + rel; }

struct Runner {
    std::string target, binpath, workdir, seedfile;
    int calls = 0;
    Runner(const std::string& t, const std::string& root) : target(t) {
        binpath = home_path(std::string("detsim-F/") + (t == "kvd" ? "kvd" : "vm"));
        workdir = root + "/run_" + t;
        make_dirs(workdir);
        seedfile = workdir + "/seed.bin";
    }
    std::pair<std::set<std::pair<u64, long long>>, std::string> run(const std::vector<unsigned char>& bytes) {
        calls++;
        write_file(seedfile, std::string(bytes.begin(), bytes.end()));
        for (auto& fn : list_dir(workdir)) {
            if (starts_with(fn, "drcov.")) remove_file(workdir + "/" + fn);
        }
        std::string drhome = home_path("detsim-F/tools/DynamoRIO-Linux-11.92.20811");
        std::vector<std::string> cmd = {drhome + "/bin64/drrun", "-c",
                                        drhome + "/tools/lib64/release/libdrcov.so", "-dump_text", "--",
                                        binpath, seedfile};
        std::string out;
        run_capture(cmd, out, workdir);
        std::string bh = "none";
        auto p = out.find("hash=");
        if (p != std::string::npos) {
            std::string h = out.substr(p + 5, 16);
            bool hex = h.size() == 16;
            for (char c : h)
                if (!std::isxdigit((unsigned char)c)) hex = false;
            if (hex) bh = h;
        }
        std::set<std::pair<u64, long long>> cov;
        for (auto& fn : list_dir(workdir)) {
            if (!starts_with(fn, "drcov.") || !ends_with(fn, ".log")) continue;
            std::string data;
            read_file(workdir + "/" + fn, data);
            std::map<int, std::string> mods;
            bool in_table = false;
            for (auto& line : split_lines(data)) {
                if (starts_with(line, "Module Table")) {
                    in_table = true;
                    continue;
                }
                if (in_table) {
                    if (starts_with(line, "Columns:")) continue;
                    // MOD_RE: id, ..., path at last comma field
                    auto toks = split_ws(line);
                    if (!toks.empty() && toks[0].find(',') != std::string::npos) {
                        auto commas = split(trim(line), ',');
                        if (commas.size() >= 8) {
                            int id = std::atoi(trim(commas[0]).c_str());
                            std::string path = trim(commas[7]);
                            mods[id] = path;
                            continue;
                        }
                    }
                    in_table = false;
                }
                if (starts_with(line, "module[")) {
                    auto rb = line.find(']');
                    if (rb == std::string::npos) continue;
                    int id = std::atoi(line.substr(7, rb - 7).c_str());
                    auto mod_it = mods.find(id);
                    if (mod_it == mods.end() || !ends_with(mod_it->second, target)) continue;
                    auto c1 = line.find("0x", rb);
                    if (c1 == std::string::npos) continue;
                    auto c2 = line.find(',', c1);
                    if (c2 == std::string::npos) continue;
                    u64 addr = std::strtoull(line.substr(c1, c2 - c1).c_str(), nullptr, 16);
                    long long size = std::atoll(line.substr(c2 + 1).c_str());
                    cov.insert({addr, size});
                }
            }
        }
        return {cov, bh};
    }
};

std::vector<unsigned char> mutate(Rng& rng, const std::vector<unsigned char>& seed,
                                  const std::vector<std::vector<unsigned char>>* corpus, size_t maxlen = 128) {
    std::vector<unsigned char> b = seed;
    const char* muts[] = {"bitflip", "setbyte", "addbyte", "insert", "delete",
                          "duplicate", "splice", "truncate", "extend"};
    std::string op = muts[rng.below(9)];
    if (op == "bitflip") {
        if (b.empty()) b.push_back((unsigned char)rng.below(256));
        else b[rng.below(b.size())] ^= (unsigned char)(1 << rng.below(8));
    } else if (op == "setbyte") {
        if (b.empty()) b.push_back((unsigned char)rng.below(256));
        else {
            unsigned char choices[] = {0, 1, 2, 7, 8, 15, 16, 0x7f, 0x80, 0xff, (unsigned char)rng.below(256)};
            b[rng.below(b.size())] = choices[rng.below(11)];
        }
    } else if (op == "addbyte") {
        if (b.empty()) b.push_back((unsigned char)rng.below(256));
        else {
            int deltas[] = {-16, -4, -1, 1, 4, 16};
            size_t i = (size_t)rng.below(b.size());
            b[i] = (unsigned char)((b[i] + deltas[rng.below(6)]) & 0xFF);
        }
    } else if (op == "insert") {
        if (b.size() < maxlen) {
            unsigned char choices[] = {0, 1, 2, 0x55, 0xff, (unsigned char)rng.below(256)};
            b.insert(b.begin() + (long)rng.below(b.size() + 1), choices[rng.below(6)]);
        }
    } else if (op == "delete") {
        if (b.size() > 1) b.erase(b.begin() + (long)rng.below(b.size()));
    } else if (op == "duplicate") {
        if (!b.empty() && b.size() < maxlen) {
            size_t i = (size_t)rng.below(b.size());
            size_t j = std::min(b.size(), i + 1 + (size_t)rng.below(8));
            std::vector<unsigned char> dup(b.begin() + (long)i, b.begin() + (long)j);
            b.insert(b.begin() + (long)i, dup.begin(), dup.end());
        }
    } else if (op == "splice" && corpus && !corpus->empty()) {
        const auto& other = (*corpus)[rng.below(corpus->size())];
        if (!other.empty()) {
            size_t cut = rng.below(std::min(b.size(), other.size()) + 1);
            b.resize(cut);
            for (size_t k = cut; k < other.size(); k++) b.push_back(other[k]);
        }
    } else if (op == "truncate") {
        if (b.size() > 2) b.resize(1 + rng.below(b.size() - 1));
    } else if (op == "extend") {
        if (b.size() < maxlen) {
            int n = 1 + (int)rng.below(8);
            for (int k = 0; k < n; k++) b.push_back((unsigned char)rng.below(256));
        }
    }
    if (b.empty()) b.push_back((unsigned char)rng.below(256));
    return b;
}

std::string json_hex(const std::vector<unsigned char>& b) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (unsigned char c : b) {
        s.push_back(d[c >> 4]);
        s.push_back(d[c & 15]);
    }
    return s;
}

}  // namespace

int main(int argc, char** argv) {
    int iters = 500, reps = 3;
    std::string arms = "cov,blind,mixcand";
    std::string target = "kvd";
    std::string outpath;
    std::string init_hex;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--iters") iters = std::atoi(val().c_str());
        else if (a == "--reps") reps = std::atoi(val().c_str());
        else if (a == "--arms") arms = val();
        else if (a == "--target") target = val();
        else if (a == "--out") outpath = val();
        else if (a == "--init-hex") init_hex = val();
    }
    std::string root = dir_name(dir_name(exe_dir()));
    std::vector<unsigned char> init;
    if (!init_hex.empty()) {
        for (size_t i = 0; i + 1 < init_hex.size(); i += 2)
            init.push_back((unsigned char)std::strtoul(init_hex.substr(i, 2).c_str(), nullptr, 16));
    } else if (target == "kvd") {
        init.push_back(0);
        for (int i = 1; i <= 16; i++) init.push_back((unsigned char)i);
    } else {
        for (int b : {0x01, 0x55, 0x01, 0x01, 0x07, 0x06, 0xf5, 0xff}) init.push_back((unsigned char)b);
    }
    Runner runner(target, root);
    auto [c1, b1] = runner.run(init);
    auto [c2, b2] = runner.run(init);
    if (c1 != c2 || b1 != b2) {
        std::fprintf(stderr, "non-deterministic run on the same seed\n");
        return 1;
    }
    std::fprintf(stderr, "[%s] init seed: %zu blocks, bh=%s; deterministic rerun OK\n", target.c_str(),
                 c1.size(), b1.c_str());
    if (outpath.empty()) outpath = root + "/results_" + target + ".json";
    std::vector<std::string> results_json;
    for (int rep = 0; rep < reps; rep++) {
        for (auto& arm : split(arms, ',')) {
            if (arm.empty()) continue;
            Rng rng(1000 + rep);
            std::vector<std::vector<unsigned char>> corpus = {init};
            std::set<std::pair<u64, long long>> seen;
            std::set<std::string> seen_bh;
            std::string trace = "[";
            auto t0 = std::chrono::steady_clock::now();
            auto [cov0, bh0] = runner.run(init);
            seen.insert(cov0.begin(), cov0.end());
            seen_bh.insert(bh0);
            char buf[512];
            std::snprintf(buf, sizeof buf,
                          "{\"it\": 0, \"blocks\": %zu, \"new_blocks\": %zu, \"bh\": \"%s\", \"bh_new\": true, \"t\": 0.0}",
                          seen.size(), cov0.size(), bh0.c_str());
            trace += buf;
            for (int it = 1; it <= iters; it++) {
                std::vector<unsigned char> cand;
                if (arm == "cov") {
                    const auto& base = corpus[rng.below(corpus.size())];
                    cand = mutate(rng, base, &corpus, 128);
                } else if (arm == "blind") {
                    cand = mutate(rng, init, nullptr, 128);
                } else {
                    if (rng.real() < 0.15) {
                        int n = 1 + (int)rng.below(32);
                        for (int k = 0; k < n; k++) cand.push_back((unsigned char)rng.below(256));
                    } else cand = mutate(rng, init, nullptr, 128);
                }
                auto [cov, bh] = runner.run(cand);
                std::set<std::pair<u64, long long>> nw;
                for (auto& b : cov)
                    if (!seen.count(b)) nw.insert(b);
                if (arm == "cov" && !nw.empty()) corpus.push_back(cand);
                seen.insert(cov.begin(), cov.end());
                bool bh_new = !seen_bh.count(bh);
                if (bh_new) seen_bh.insert(bh);
                double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                std::snprintf(buf, sizeof buf,
                              ", {\"it\": %d, \"blocks\": %zu, \"new_blocks\": %zu, \"bh\": \"%s\", "
                              "\"bh_new\": %s, \"t\": %.3f, \"accepted\": %s}",
                              it, seen.size(), nw.size(), bh.c_str(), bh_new ? "true" : "false", t,
                              (arm == "cov" && !nw.empty()) ? "true" : "false");
                trace += buf;
            }
            trace += "]";
            double final_t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            std::string rj = "{\"arm\": \"" + arm + "\", \"rng_seed\": " + std::to_string(1000 + rep) +
                             ", \"iters\": " + std::to_string(iters) +
                             ", \"final_blocks\": " + std::to_string(seen.size()) +
                             ", \"corpus\": " + std::to_string(corpus.size()) +
                             ", \"behaviors\": " + std::to_string(seen_bh.size()) +
                             ", \"trace\": " + trace + ", \"calls\": " + std::to_string(runner.calls) + "}";
            results_json.push_back(rj);
            std::fprintf(stderr, "[%s] rep=%d arm=%-8s blocks=%4zu corpus=%3zu behaviors=%4zu time=%.1fs\n",
                         target.c_str(), rep, arm.c_str(), seen.size(), corpus.size(), seen_bh.size(), final_t);
        }
    }
    std::string out = "{\"target\": \"" + target + "\", \"init_hex\": \"" + json_hex(init) +
                      "\", \"init_blocks\": " + std::to_string(c1.size()) +
                      ", \"iters\": " + std::to_string(iters) + ", \"reps\": " + std::to_string(reps) +
                      ", \"results\": [";
    for (size_t i = 0; i < results_json.size(); i++) {
        if (i) out += ", ";
        out += results_json[i];
    }
    out += "]}";
    write_file(outpath, out);
    std::fprintf(stderr, "wrote %s\n", outpath.c_str());
    return 0;
}

// cmd_seed.cpp — `wb seed` subcommands (detsim-seed v1 helpers).
#include "commands.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>

namespace wb {

static std::vector<std::string> split_char(const std::string& s, char delim) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == delim) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    out.push_back(cur);
    return out;
}

static void parse_fault_flags(const std::vector<std::string>& flags, Seed& s) {
    for (size_t i = 0; i < flags.size(); i++) {
        const std::string& f = flags[i];
        auto val = [&](std::string& out) -> bool {
            size_t eq = f.find('=');
            if (eq != std::string::npos) {
                out = f.substr(eq + 1);
                return true;
            }
            if (i + 1 < flags.size()) {
                out = flags[++i];
                return true;
            }
            return false;
        };
        auto name = [&]() -> std::string {
            size_t eq = f.find('=');
            return eq == std::string::npos ? f : f.substr(0, eq);
        };
        std::string nm = name();
        std::string v;
        // "@<at>[,k=v...]" suffix parser shared by the fault flags below
        auto apply_suffix = [](Event& e, const std::string& rest) {
            for (const std::string& part : split_char(rest, ',')) {
                if (part.empty()) continue;
                if (starts_with(part, "until=")) e.until = seed_num(part.substr(6));
                else if (starts_with(part, "pct=")) e.pct = seed_num(part.substr(4));
                else if (starts_with(part, "path=")) e.path = part.substr(5);
                else if (starts_with(part, "actor=")) e.actor = seed_num(part.substr(6));
                else if (starts_with(part, "count=")) e.count = seed_num(part.substr(6));
                else if (starts_with(part, "signal=")) e.signal = seed_signal(part.substr(7));
            }
        };
        if (nm == "--seed") {
            if (val(v)) s.seed = seed_num(v);
        } else if (nm == "--out") {
            val(v);
        } else if (nm == "--disk-errno") {
            if (!val(v)) continue;
            size_t atpos = v.find('@');
            std::string ename = atpos == std::string::npos ? v : v.substr(0, atpos);
            std::string rest = atpos == std::string::npos ? "" : v.substr(atpos + 1);
            Event e;
            e.op = "disk.errno";
            e.at = 1;
            e.ops = 15;
            e.count = 1;
            if (!rest.empty()) {
                auto parts = split_char(rest, ',');
                if (!parts.empty() && !parts[0].empty()) e.at = seed_num(parts[0]);
                for (size_t k = 1; k < parts.size(); k++) {
                    if (starts_with(parts[k], "count=") || starts_with(parts[k], "pct=") ||
                        starts_with(parts[k], "path=") || starts_with(parts[k], "until="))
                        apply_suffix(e, parts[k]);
                    else if (!parts[k].empty() && !(e.pct && starts_with(parts[k], "pct")))
                        e.ops = seed_ops(parts[k]);
                }
            }
            e.errno_v = seed_errno(ename);
            s.events.push_back(e);
        } else if (nm == "--clock-jump" || nm == "--net-loss" || nm == "--net-delay" ||
                   nm == "--proc-kill" || nm == "--proc-pause") {
            if (!val(v)) continue;
            Event e;
            e.op = nm == "--clock-jump"  ? "clock.jump"
                  : nm == "--net-loss"   ? "net.loss"
                  : nm == "--net-delay"  ? "net.delay"
                  : nm == "--proc-kill"  ? "proc.kill"
                                         : "proc.pause";
            if (e.op == "proc.kill") e.count = 1;
            std::string head = v, tail;
            size_t p = v.find('@');
            if (p != std::string::npos) {
                head = v.substr(0, p);
                tail = v.substr(p + 1);
            }
            if (e.op == "clock.jump") e.ms = seed_num(head);
            else if (e.op == "net.loss") e.pct = seed_num(head);
            else if (e.op == "net.delay") e.ms = seed_num(head);
            else if (e.op == "proc.kill" || e.op == "proc.pause") {
                // --proc-kill 25[,actor=N,signal=SIGTERM,count=N]  (no '@' form)
                auto parts = split_char(head, ',');
                e.at = seed_num(parts[0]);
                for (size_t k = 1; k < parts.size(); k++) apply_suffix(e, parts[k]);
                s.events.push_back(e);
                continue;
            }
            if (!tail.empty()) {
                auto parts = split_char(tail, ',');
                e.at = seed_num(parts[0]);
                for (size_t k = 1; k < parts.size(); k++) apply_suffix(e, parts[k]);
            }
            s.events.push_back(e);
        } else if (nm == "--sched-pick") {
            if (!val(v)) continue;
            size_t p = v.find('=');
            Event e;
            e.op = "sched.pick";
            e.at = seed_num(p == std::string::npos ? v : v.substr(0, p));
            e.actor = p == std::string::npos ? 1 : seed_num(v.substr(p + 1));
            s.events.push_back(e);
        }
    }
}

static bool load_seed_file(const std::string& path, Seed& s) {
    s = Seed::load(path);
    if (!s.ok) {
        fprintf(stderr, "world-balance: %s: %s\n", path.c_str(), s.error.c_str());
        return false;
    }
    return true;
}

int cmd_seed(std::vector<std::string> args) {
    if (args.empty()) {
        fprintf(stderr,
                "usage: wb seed new|show|hash|check|diff|mutate|frombytes|from-chaosmesh ...\n");
        return 2;
    }
    std::string sub = args[0];
    std::vector<std::string> rest(args.begin() + 1, args.end());
    if (sub == "from-chaosmesh") return seed_from_chaosmesh(rest);
    if (sub == "new") {
        Seed s;
        s.seed = 1;
        std::string out;
        parse_fault_flags(rest, s);
        for (size_t i = 0; i < rest.size(); i++) {
            if (rest[i] == "--out" && i + 1 < rest.size()) out = rest[i + 1];
            if (starts_with(rest[i], "--out=")) out = rest[i].substr(6);
        }
        if (!out.empty()) {
            if (!s.save(out)) {
                fprintf(stderr, "world-balance: cannot write %s\n", out.c_str());
                return 2;
            }
            printf("%s hash=%s\n", out.c_str(), s.hash().c_str());
        } else {
            printf("%s", s.dumps().c_str());
            printf("# hash=%s\n", s.hash().c_str());
        }
        return 0;
    }
    if (sub == "show" && !rest.empty()) {
        Seed s;
        if (!load_seed_file(rest[0], s)) return 2;
        printf("%s", s.canonical().c_str());
        return 0;
    }
    if (sub == "hash" && !rest.empty()) {
        Seed s;
        if (!load_seed_file(rest[0], s)) return 2;
        printf("%s\n", s.hash().c_str());
        return 0;
    }
    if (sub == "diff" && rest.size() >= 2) {
        Seed a, b;
        if (!load_seed_file(rest[0], a) || !load_seed_file(rest[1], b)) return 2;
        printf("%s\n", a.diff(b).c_str());
        return 0;
    }
    if (sub == "frombytes" && !rest.empty()) {
        std::vector<unsigned char> bytes;
        const std::string& h = rest[0];
        for (size_t i = 0; i + 1 < h.size(); i += 2) {
            bytes.push_back((unsigned char)strtoul(h.substr(i, 2).c_str(), nullptr, 16));
        }
        printf("%s", frombytes_legacy(bytes).dumps().c_str());
        return 0;
    }
    if (sub == "mutate" && !rest.empty()) {
        Seed s;
        if (!load_seed_file(rest[0], s)) return 2;
        long long rng_n = 1;
        std::string out;
        for (size_t i = 1; i < rest.size(); i++) {
            if (rest[i] == "--rng" && i + 1 < rest.size()) rng_n = seed_num(rest[++i]);
            else if (starts_with(rest[i], "--rng=")) rng_n = seed_num(rest[i].substr(6));
            else if (rest[i] == "--out" && i + 1 < rest.size()) out = rest[++i];
            else if (starts_with(rest[i], "--out=")) out = rest[i].substr(6);
        }
        std::mt19937_64 rng((uint64_t)rng_n);
        Seed m = mutate(rng, s);
        if (!out.empty()) {
            m.save(out);
            printf("%s hash=%s\n", out.c_str(), m.hash().c_str());
        } else {
            printf("%s", m.dumps().c_str());
        }
        return 0;
    }
    if (sub == "check") {
        int bad = 0;
        for (const auto& f : rest) {
            if (!path_exists(f)) {
                printf("FAIL %s: no such file\n", f.c_str());
                bad++;
                continue;
            }
            Seed s = Seed::load(f);
            if (!s.ok) {
                printf("FAIL %s: %s\n", f.c_str(), s.error.c_str());
                bad++;
                continue;
            }
            printf("OK   %s  hash=%s events=%zu\n", f.c_str(), s.hash().c_str(), s.events.size());
        }
        return bad ? 1 : 0;
    }
    fprintf(stderr, "world-balance: unknown seed subcommand\n");
    return 2;
}

}  // namespace wb

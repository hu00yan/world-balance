// seed.cpp — detsim-seed v1 parser, canonical form, hash, diff, mutate.
#include "seed.hpp"
#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>

namespace wb {

static const std::map<std::string, long long>& errn_map() {
    static const std::map<std::string, long long> m = {
        {"EPERM", 1},  {"ENOENT", 2}, {"EIO", 5},     {"EBADF", 9},     {"EAGAIN", 11},
        {"ENOMEM", 12}, {"EBUSY", 16}, {"ENODEV", 19}, {"ENOSPC", 28},   {"EROFS", 30},
        {"EPIPE", 32}, {"ENOTEMPTY", 39}, {"ECONNRESET", 104}, {"ETIMEDOUT", 110},
        {"EINTR", 4},  {"EINVAL", 22}, {"EDQUOT", 122},
    };
    return m;
}

std::string errno_name(long long n) {
    for (auto& kv : errn_map())
        if (kv.second == n) return kv.first;
    return std::to_string(n);
}

static const std::map<std::string, long long>& signal_map() {
    static const std::map<std::string, long long> m = {
        {"SIGHUP", 1},  {"SIGINT", 2},   {"SIGQUIT", 3}, {"SIGABRT", 6}, {"SIGKILL", 9},
        {"SIGUSR1", 10}, {"SIGSEGV", 11}, {"SIGUSR2", 12}, {"SIGPIPE", 13}, {"SIGTERM", 15},
    };
    return m;
}

std::string signal_name(long long n) {
    for (auto& kv : signal_map())
        if (kv.second == n) return kv.first;
    return std::to_string(n);
}

long long seed_signal(const std::string& v) {
    auto it = signal_map().find(v);
    if (it != signal_map().end()) return it->second;
    return seed_num(v);
}

long long seed_num(const std::string& v) {
    if (v.empty()) return 0;
    errno = 0;
    char* end = nullptr;
    long long r = strtoll(v.c_str(), &end, 0);
    if (errno != 0 || end == v.c_str()) return 0;
    return r;
}

long long seed_errno(const std::string& v) {
    auto it = errn_map().find(v);
    if (it != errn_map().end()) return it->second;
    return seed_num(v);
}

long long seed_ops(const std::string& v) {
    if (v.empty()) return 15;
    errno = 0;
    char* end = nullptr;
    long long n = strtoll(v.c_str(), &end, 0);
    if (end && *end == '\0' && end != v.c_str() && errno == 0) {
        return n ? n : 15;
    }
    long long mask = 0;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        if (cur == "write") mask |= 1;
        else if (cur == "fsync") mask |= 2;
        else if (cur == "open") mask |= 4;
        else if (cur == "read") mask |= 8;
        else mask |= seed_num(cur);
        cur.clear();
    };
    for (char c : v) {
        if (c == ',' || c == '+') flush();
        else cur.push_back(c);
    }
    flush();
    return mask ? mask : 15;
}

std::string Event::canon() const {
    char buf[256];
    const long long sig = signal ? signal : 9;
    if (op == "clock.jump") {
        snprintf(buf, sizeof buf, "clock.jump at=%lld ms=%lld", at, ms);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    if (op == "disk.errno") {
        snprintf(buf, sizeof buf, "disk.errno at=%lld count=%lld errno=%lld ops=%lld", at, count,
                 errno_v, ops);
        if (!path.empty())
            snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " path=%s", path.c_str());
        if (pct > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " pct=%lld", pct);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    if (op == "net.loss") {
        snprintf(buf, sizeof buf, "net.loss at=%lld pct=%lld", at, pct);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    if (op == "net.delay") {
        snprintf(buf, sizeof buf, "net.delay at=%lld ms=%lld", at, ms);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    if (op == "sched.pick") {
        snprintf(buf, sizeof buf, "sched.pick actor=%lld at=%lld", actor, at);
        return buf;
    }
    if (op == "proc.kill") {
        snprintf(buf, sizeof buf, "proc.kill at=%lld actor=%lld count=%lld signal=%lld", at, actor,
                 count, sig);
        return buf;
    }
    if (op == "proc.pause") {
        snprintf(buf, sizeof buf, "proc.pause at=%lld actor=%lld", at, actor);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    return op + " at=" + std::to_string(at) + " value=" + value;
}

std::string Event::display() const {
    if (op == "disk.errno") {
        std::string err = errno_name(errno_v);
        std::string ops_s;
        if (ops >= 1 && ops <= 15) {
            std::vector<std::string> names;
            if (ops & 1) names.push_back("write");
            if (ops & 2) names.push_back("fsync");
            if (ops & 4) names.push_back("open");
            if (ops & 8) names.push_back("read");
            if (!names.empty()) {
                for (size_t i = 0; i < names.size(); i++) {
                    if (i) ops_s += ",";
                    ops_s += names[i];
                }
            }
        }
        if (ops_s.empty()) ops_s = std::to_string(ops);
        char buf[256];
        snprintf(buf, sizeof buf, "disk.errno at=%lld errno=%s ops=%s count=%lld", at, err.c_str(),
                 ops_s.c_str(), count);
        if (!path.empty())
            snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " path=%s", path.c_str());
        if (pct > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " pct=%lld", pct);
        if (until > 0) snprintf(buf + strlen(buf), sizeof buf - strlen(buf), " until=%lld", until);
        return buf;
    }
    if (op == "proc.kill") {
        char buf[256];
        snprintf(buf, sizeof buf, "proc.kill at=%lld actor=%lld count=%lld signal=%s", at, actor,
                 count, signal_name(signal ? signal : 9).c_str());
        return buf;
    }
    return canon();
}

std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> toks;
    std::string cur;
    for (char c : s) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!cur.empty()) {
                toks.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) toks.push_back(cur);
    return toks;
}

static bool seed_num_ok(const std::string& v) {
    if (v.empty()) return false;
    size_t i = (v[0] == '-' || v[0] == '+') ? 1 : 0;
    if (i >= v.size()) return false;
    for (; i < v.size(); i++)
        if (v[i] < '0' || v[i] > '9') return false;
    return true;
}

static bool seed_errno_ok(const std::string& v) {
    return errn_map().count(v) || seed_num_ok(v);
}

static bool seed_signal_ok(const std::string& v) {
    if (signal_map().count(v)) return true;
    return seed_num_ok(v) && seed_num(v) > 0 && seed_num(v) < 32;
}

static bool seed_ops_ok(const std::string& v) {
    if (seed_num_ok(v)) return true;
    std::string cur;
    auto flush = [&](std::string part) -> bool {
        return part.empty() || part == "write" || part == "fsync" || part == "open" ||
               part == "read" || seed_num_ok(part);
    };
    for (char c : v) {
        if (c == ',' || c == '+') {
            if (!flush(cur)) return false;
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    return flush(cur);
}

// Tokens each event op may carry. Anything else in a seed file is a parse error:
// silently dropping a token turns "50% of calls fail" into "every call fails".
static const std::vector<std::string>* seed_tokens_for(const std::string& op) {
    static const std::map<std::string, std::vector<std::string>> m = {
        {"clock.jump", {"at", "ms", "until"}},
        {"disk.errno", {"at", "errno", "ops", "count", "pct", "path", "until"}},
        {"net.loss", {"at", "pct", "until"}},
        {"net.delay", {"at", "ms", "until"}},
        {"sched.pick", {"at", "actor"}},
        {"proc.kill", {"at", "actor", "count", "signal", "until"}},
        {"proc.pause", {"at", "actor", "until"}},
        {"effect.", {"at", "value"}},
    };
    if (starts_with(op, "effect.")) return &m.at("effect.");
    auto it = m.find(op);
    return it == m.end() ? nullptr : &it->second;
}

Seed Seed::loads(const std::string& text) {
    Seed s;
    s.seed = 0;
    bool seed_set = false;
    int lineno = 0;
    auto fail = [&](const std::string& msg) {
        if (s.ok) {
            s.ok = false;
            s.error = "line " + std::to_string(lineno) + ": " + msg;
        }
        s.events.clear();
    };
    for (const std::string& raw : split_lines(text)) {
        lineno++;
        std::string line = trim(raw);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (!seed_set) {
                size_t p = line.find("seed=");
                if (p != std::string::npos) {
                    std::string rest = line.substr(p + 5);
                    auto toks = split_ws(rest);
                    if (!toks.empty()) {
                        s.seed = seed_num(toks[0]);
                        seed_set = true;
                    }
                }
            }
            continue;
        }
        auto tok = split_ws(line);
        if (tok.empty()) continue;
        if (tok[0] == "seed") {
            if (tok.size() > 1) {
                s.seed = seed_num(tok[1]);
                seed_set = true;
            }
            continue;
        }
        Event e;
        e.op = tok[0];
        e.at = 1;
        e.ops = 15;
        bool has_at = false;
        const std::vector<std::string>* allowed = seed_tokens_for(e.op);
        if (!allowed) {
            fail("unknown event op '" + e.op + "'");
            continue;
        }
        for (size_t i = 1; i < tok.size(); i++) {
            size_t eq = tok[i].find('=');
            if (eq == std::string::npos) {
                if (starts_with(e.op, "effect.")) {
                    e.value = tok[i];
                    e.has_value = true;
                } else {
                    fail("token '" + tok[i] + "' is not key=value (event '" + e.op + "')");
                }
                continue;
            }
            std::string k = tok[i].substr(0, eq);
            std::string v = tok[i].substr(eq + 1);
            if (std::find(allowed->begin(), allowed->end(), k) == allowed->end()) {
                fail("unknown token '" + k + "' for event '" + e.op + "'");
                continue;
            }
            if (k == "at") {
                if (!seed_num_ok(v)) {
                    fail("bad value for at: '" + v + "'");
                    continue;
                }
                e.at = seed_num(v);
                has_at = true;
            } else if (k == "ms") {
                if (!seed_num_ok(v)) {
                    fail("bad value for ms: '" + v + "'");
                    continue;
                }
                e.ms = seed_num(v);
            } else if (k == "pct") {
                if (!seed_num_ok(v) || seed_num(v) < 0 || seed_num(v) > 100) {
                    fail("bad value for pct: '" + v + "'");
                    continue;
                }
                e.pct = seed_num(v);
            } else if (k == "errno") {
                if (!seed_errno_ok(v)) {
                    fail("bad value for errno: '" + v + "'");
                    continue;
                }
                e.errno_v = seed_errno(v);
            } else if (k == "ops") {
                if (!seed_ops_ok(v)) {
                    fail("bad value for ops: '" + v + "'");
                    continue;
                }
                e.ops = seed_ops(v);
            } else if (k == "count") {
                if (!seed_num_ok(v)) {
                    fail("bad value for count: '" + v + "'");
                    continue;
                }
                e.count = seed_num(v);
            } else if (k == "actor") {
                if (!seed_num_ok(v)) {
                    fail("bad value for actor: '" + v + "'");
                    continue;
                }
                e.actor = seed_num(v);
            } else if (k == "until") {
                if (!seed_num_ok(v) || seed_num(v) <= 0) {
                    fail("bad value for until: '" + v + "'");
                    continue;
                }
                e.until = seed_num(v);
            } else if (k == "path") {
                if (v.empty()) {
                    fail("empty path filter");
                    continue;
                }
                e.path = v;
            } else if (k == "signal") {
                if (!seed_signal_ok(v)) {
                    fail("bad value for signal: '" + v + "'");
                    continue;
                }
                e.signal = seed_signal(v);
            } else if (k == "value") {
                e.value = v;
                e.has_value = true;
            }
        }
        if (starts_with(e.op, "effect.") && !has_at) e.at = 0;
        s.events.push_back(e);
    }
    return s;
}

Seed Seed::load(const std::string& path) {
    std::string text;
    if (!read_file(path, text)) {
        Seed s;
        s.ok = false;
        s.error = "cannot read " + path;
        return s;
    }
    return loads(text);
}

std::string fnv1a_hex(const std::string& s) {
    uint64_t h = 0xcbf29ce484222325ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    char buf[32];
    snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

std::string Seed::canonical() const {
    std::vector<std::pair<long long, std::string>> lines;
    for (const auto& e : events) lines.emplace_back(e.at, e.canon());
    std::sort(lines.begin(), lines.end());
    std::string body = "seed=" + std::to_string(seed) + "\n";
    for (auto& l : lines) body += l.second + "\n";
    return body;
}

std::string Seed::hash() const { return fnv1a_hex(canonical()); }

std::string Seed::dumps() const {
    std::string out = "# detsim-seed v1 seed=" + std::to_string(seed) + " hash=" + hash() + "\n";
    std::vector<std::pair<long long, std::string>> lines;
    for (const auto& e : events) lines.emplace_back(e.at, e.display());
    std::sort(lines.begin(), lines.end());
    for (auto& l : lines) out += l.second + "\n";
    return out;
}

bool Seed::save(const std::string& path) const { return write_file(path, dumps()); }

std::string Seed::diff(const Seed& other) const {
    std::vector<std::string> a, b;
    for (const auto& e : events) a.push_back(e.canon());
    for (const auto& e : other.events) b.push_back(e.canon());
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    std::vector<std::string> out;
    if (seed != other.seed)
        out.push_back("seed: " + std::to_string(seed) + " -> " + std::to_string(other.seed));
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) {
            i++;
            j++;
        } else if (a[i] < b[j]) {
            out.push_back("- " + a[i]);
            i++;
        } else {
            out.push_back("+ " + b[j]);
            j++;
        }
    }
    while (i < a.size()) out.push_back("- " + a[i++]);
    while (j < b.size()) out.push_back("+ " + b[j++]);
    if (out.empty()) out.push_back("identical (hash " + hash() + ")");
    std::string r;
    for (size_t k = 0; k < out.size(); k++) {
        if (k) r += "\n";
        r += out[k];
    }
    return r;
}

static long long ri(std::mt19937_64& rng, long long n) {
    return (long long)(rng() % (uint64_t)n);
}
template <typename T>
static T pick(std::mt19937_64& rng, const std::vector<T>& v) {
    return v[(size_t)ri(rng, (long long)v.size())];
}

Event random_event(std::mt19937_64& rng, const std::string& kind) {
    Event e;
    e.op = kind;
    e.at = 1 + ri(rng, 39);
    if (kind == "clock.jump") {
        e.ms = pick<long long>(rng, {1, 10, 100, 1000, 5000});
    } else if (kind == "disk.errno") {
        std::vector<long long> errs;
        for (auto& kv : errn_map()) errs.push_back(kv.second);
        e.errno_v = pick<long long>(rng, errs);
        e.ops = pick<long long>(rng, {1, 2, 4, 8, 15});
        e.count = pick<long long>(rng, {0, 1, 2});
    } else if (kind == "net.loss") {
        e.pct = pick<long long>(rng, {1, 10, 25, 50, 100});
    } else if (kind == "net.delay") {
        e.ms = pick<long long>(rng, {0, 1, 5});
    } else {
        e.op = "sched.pick";
        e.actor = pick<long long>(rng, {1, 2});
    }
    return e;
}

Seed mutate(std::mt19937_64& rng, const Seed& in) {
    Seed s = in;
    long long op = ri(rng, 8);
    static const std::vector<std::string> kinds = {"clock.jump", "disk.errno", "net.loss",
                                                   "net.delay", "sched.pick"};
    if (op == 0 || s.events.empty()) {
        s.events.push_back(random_event(rng, pick<std::string>(rng, kinds)));
    } else if (op == 1 && s.events.size() > 1) {
        s.events.erase(s.events.begin() + (long)ri(rng, (long long)s.events.size()));
    } else if (op == 2) {
        Event& e = s.events[(size_t)ri(rng, (long long)s.events.size())];
        long long d = pick<long long>(rng, {-5, -2, -1, 1, 2, 5, 10});
        e.at = std::max(0LL, e.at + d);
    } else if (op == 3) {
        Event& e = s.events[(size_t)ri(rng, (long long)s.events.size())];
        if (e.op == "clock.jump" || e.op == "net.delay") {
            long long d = pick<long long>(rng, {-500, -50, -10, -1, 1, 10, 50, 500});
            e.ms = std::max(0LL, e.ms + d);
        } else if (e.op == "net.loss") {
            long long extra = ri(rng, 101);
            e.pct = pick<long long>(rng, {0, 1, 5, 10, 25, 50, 75, 100, extra});
        } else if (e.op == "disk.errno") {
            bool a = (rng() % 1000000) < 500000;
            if (a) {
                std::vector<long long> errs;
                for (auto& kv : errn_map()) errs.push_back(kv.second);
                errs.push_back(0);
                e.errno_v = pick<long long>(rng, errs);
            } else {
                e.ops = pick<long long>(rng, {1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 15});
            }
            if ((rng() % 1000000) < 300000) e.count = pick<long long>(rng, {0, 1, 2, 3});
        } else if (e.op == "sched.pick") {
            e.actor = pick<long long>(rng, {1, 2, 3, 4});
        }
    } else if (op == 4) {
        Event e = random_event(rng, pick<std::string>(rng, kinds));
        size_t pos = (size_t)ri(rng, (long long)s.events.size() + 1);
        s.events.insert(s.events.begin() + (long)pos, e);
    } else if (op == 5 && s.events.size() < 24) {
        s.events.push_back(s.events[(size_t)ri(rng, (long long)s.events.size())]);
    } else if (op == 6) {
        uint64_t v = (uint64_t)s.seed ^ (1ULL << ri(rng, 32));
        s.seed = (long long)v;
        if (s.seed == 0) s.seed = 1;
    } else {
        Event& e = s.events[(size_t)ri(rng, (long long)s.events.size())];
        if (e.op == "sched.pick") e.actor = pick<long long>(rng, {1, 2, 3});
    }
    return s;
}

Seed frombytes_legacy(const std::vector<unsigned char>& b) {
    static const std::vector<std::string> errn = {"",    "EIO",   "ENOSPC", "EACCES",
                                                  "EPERM", "ENXIO", "EINTR",  "EBUSY",
                                                  "EROFS", "ENOMEM", "EFBIG"};
    auto byte = [&](size_t i) -> unsigned long long { return i < b.size() ? b[i] : 0; };
    long long err_idx = (long long)(byte(0) % errn.size());
    long long at = (long long)byte(1);
    long long ops = (long long)(byte(2) & 15);
    if (ops == 0) ops = 15;
    long long jump_ms = (long long)byte(3) * 4;
    long long jump_at = (long long)byte(4);
    long long loss = (long long)(byte(5) % 101);
    long long delay = (long long)(byte(6) / 16);
    long long fault_at = (long long)(byte(7) ? byte(7) : 1);
    unsigned long long sd = 0;
    for (int i = 0; i < 8; i++) sd |= ((unsigned long long)byte(8 + i)) << (8 * i);
    Seed s;
    s.seed = (long long)(sd ? sd : 1);
    if (err_idx) {
        Event e;
        e.op = "disk.errno";
        e.at = at ? at : fault_at;
        e.errno_v = seed_errno(errn[(size_t)err_idx]);
        e.ops = ops;
        s.events.push_back(e);
    }
    if (jump_ms && jump_at) {
        Event e;
        e.op = "clock.jump";
        e.at = jump_at;
        e.ms = jump_ms;
        s.events.push_back(e);
    }
    if (loss) {
        Event e;
        e.op = "net.loss";
        e.at = fault_at;
        e.pct = loss;
        s.events.push_back(e);
    }
    if (delay) {
        Event e;
        e.op = "net.delay";
        e.at = fault_at;
        e.ms = delay;
        s.events.push_back(e);
    }
    return s;
}

}  // namespace wb

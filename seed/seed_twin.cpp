// seed_twin.cpp — reference twin of the detsim-seed v1 plan format
// (ported from the Python twin seed/detsim_seed.py). Canonical text is
// "seed=<n>\n" + canonical event lines sorted by (at, line), hashed with
// FNV-1a 64. CLI: hash|show|diff|mutate --rng N [--out FILE]|frombytes HEX|json
#include "../tools/wb_util.hpp"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

using namespace wbu;

namespace {

const u64 FNV_OFFSET = 0xcbf29ce484222325ULL;
const u64 FNV_PRIME = 0x100000001b3ULL;

struct SeedError {
    std::string msg;
};

const std::vector<std::pair<std::string, int>> ERRNO_PAIRS = {
    {"EPERM", 1}, {"ENOENT", 2}, {"EIO", 5}, {"EBADF", 9}, {"EAGAIN", 11},
    {"ENOMEM", 12}, {"EBUSY", 16}, {"ENODEV", 19}, {"ENOSPC", 28}, {"EROFS", 30},
    {"EPIPE", 32}, {"ENOTEMPTY", 39}, {"ECONNRESET", 104}, {"ETIMEDOUT", 110},
    {"EINTR", 4}, {"EINVAL", 22}, {"EDQUOT", 122},
};
const std::vector<std::pair<std::string, int>> OPS_PAIRS = {
    {"write", 1}, {"fsync", 2}, {"open", 4}, {"read", 8}};
const std::vector<std::pair<std::string, int>> SIGNAL_PAIRS = {
    {"SIGHUP", 1}, {"SIGINT", 2}, {"SIGQUIT", 3}, {"SIGABRT", 6}, {"SIGKILL", 9},
    {"SIGUSR1", 10}, {"SIGSEGV", 11}, {"SIGUSR2", 12}, {"SIGPIPE", 13}, {"SIGTERM", 15}};

const std::vector<std::pair<std::string, std::vector<std::string>>> ALLOWED_TOKENS = {
    {"clock.jump", {"at", "ms", "until"}},
    {"disk.errno", {"at", "errno", "ops", "count", "pct", "path", "until"}},
    {"net.loss", {"at", "pct", "until"}},
    {"net.delay", {"at", "ms", "until"}},
    {"sched.pick", {"at", "actor"}},
    {"proc.kill", {"at", "actor", "count", "signal", "until"}},
    {"proc.pause", {"at", "actor", "until"}},
    {"effect.", {"at", "value"}},
};

bool lookup_int(const std::vector<std::pair<std::string, int>>& tab, const std::string& k, int& out) {
    for (auto& kv : tab)
        if (kv.first == k) { out = kv.second; return true; }
    return false;
}
std::string lookup_name(const std::vector<std::pair<std::string, int>>& tab, int v, bool& ok) {
    for (auto& kv : tab)
        if (kv.second == v) { ok = true; return kv.first; }
    ok = false;
    return "";
}

// Python int(v, 0): digits with optional 0x/0o/0b prefix; full-string strict.
bool py_int(const std::string& v, long long& out) {
    std::string s = trim(v);
    if (s.empty()) return false;
    int base = 10;
    size_t i = 0;
    bool neg = false;
    if (s[i] == '+' || s[i] == '-') { neg = s[i] == '-'; i++; }
    if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) { base = 16; i += 2; }
    else if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'o' || s[i + 1] == 'O')) { base = 8; i += 2; }
    else if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'b' || s[i + 1] == 'B')) { base = 2; i += 2; }
    if (i >= s.size()) return false;
    long long val = 0;
    for (; i < s.size(); i++) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        val = val * base + d;
    }
    // Leading zeros without a prefix are rejected by Python's int(v, 0) ("010").
    if (base == 10) {
        size_t j = (s[0] == '+' || s[0] == '-') ? 1 : 0;
        size_t digs = s.size() - j;
        if (digs > 1 && s[j] == '0') return false;
    }
    out = neg ? -val : val;
    return true;
}

long long num_or(const std::string& v) {
    long long x;
    return py_int(v, x) ? x : 0;
}

unsigned long long parse_seed_val(const std::string& v) {
    std::string s = trim(v);
    if (s.empty()) return 0;
    int base = 10;
    size_t i = 0;
    if (s[i] == '+') i++;
    if (i + 1 < s.size() && s[i] == '0' && (s[i+1] == 'x' || s[i+1] == 'X')) { base = 16; i += 2; }
    if (i >= s.size()) return 0;
    unsigned long long val = 0;
    for (; i < s.size(); i++) {
        char c = s[i];
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return 0;
        if (d >= base) return 0;
        val = val * base + d;
    }
    return val;
}

long long errno_or(const std::string& v) {
    int x;
    if (lookup_int(ERRNO_PAIRS, v, x)) return x;
    return num_or(v);
}

long long ops_or(const std::string& v) {
    long long x;
    if (py_int(v, x)) return x;
    long long m = 0;
    for (auto& part : split(v, ',')) {
        int b;
        if (lookup_int(OPS_PAIRS, part, b)) m |= b;
        else if (!part.empty()) m |= num_or(part);
    }
    return m ? m : 15;
}

struct FieldMap {
    std::map<std::string, std::string> str;
    std::map<std::string, long long> num;
    bool has(const std::string& k) const { return str.count(k) || num.count(k); }
    std::string get_s(const std::string& k, const std::string& d = "") const {
        auto it = str.find(k);
        return it == str.end() ? d : it->second;
    }
    long long get_n(const std::string& k, long long d = 0) const {
        auto it = num.find(k);
        return it == num.end() ? d : it->second;
    }
    void set_n(const std::string& k, long long v) {
        num[k] = v;
        str.erase(k);
    }
    void set_s(const std::string& k, const std::string& v) {
        str[k] = v;
        num.erase(k);
    }
};

struct Event {
    std::string op;
    FieldMap f;

    long long at() const { return f.get_n("at", 1); }
    std::string until_s() const {
        long long u = f.get_n("until", 0);
        return u > 0 ? " until=" + std::to_string(u) : "";
    }
    std::string path_s() const {
        std::string p = f.get_s("path");
        return p.empty() ? "" : " path=" + p;
    }
    std::string pct_s() const {
        long long p = f.get_n("pct", 0);
        return p > 0 ? " pct=" + std::to_string(p) : "";
    }
    std::string canon() const {
        char b[64];
        if (op == "clock.jump") {
            return "clock.jump at=" + std::to_string(at()) + " ms=" + std::to_string(f.get_n("ms", 0)) + until_s();
        }
        if (op == "disk.errno") {
            return "disk.errno at=" + std::to_string(at()) + " count=" + std::to_string(f.get_n("count", 0)) +
                   " errno=" + std::to_string(f.get_n("errno", 0)) + " ops=" + std::to_string(f.get_n("ops", 15)) +
                   path_s() + pct_s() + until_s();
        }
        if (op == "net.loss") {
            return "net.loss at=" + std::to_string(at()) + " pct=" + std::to_string(f.get_n("pct", 0)) + until_s();
        }
        if (op == "net.delay") {
            return "net.delay at=" + std::to_string(at()) + " ms=" + std::to_string(f.get_n("ms", 0)) + until_s();
        }
        if (op == "sched.pick") {
            return "sched.pick actor=" + std::to_string(f.get_n("actor", 0)) + " at=" + std::to_string(at());
        }
        if (op == "proc.kill") {
            long long sig = f.get_n("signal", 9);
            if (sig == 0) sig = 9;
            return "proc.kill at=" + std::to_string(at()) + " actor=" + std::to_string(f.get_n("actor", 0)) +
                   " count=" + std::to_string(f.get_n("count", 0)) + " signal=" + std::to_string(sig) + until_s();
        }
        if (op == "proc.pause") {
            return "proc.pause at=" + std::to_string(at()) + " actor=" + std::to_string(f.get_n("actor", 0)) + until_s();
        }
        (void)b;
        return op + " at=" + std::to_string(at()) + " value=" + f.get_s("value", "");
    }
    std::string display() const {
        if (op == "disk.errno") {
            long long ev = f.get_n("errno", 0);
            bool found;
            std::string err = lookup_name(ERRNO_PAIRS, (int)ev, found);
            if (!found) err = std::to_string(ev);
            long long ops = f.get_n("ops", 15);
            std::vector<std::string> names;
            for (auto& kv : OPS_PAIRS)
                if (ops & kv.second) names.push_back(kv.first);
            std::string ops_s;
            if (ops >= 1 && ops <= 15 && !names.empty()) {
                for (size_t i = 0; i < names.size(); i++) {
                    if (i) ops_s += ",";
                    ops_s += names[i];
                }
            } else ops_s = std::to_string(ops);
            return "disk.errno at=" + std::to_string(at()) + " errno=" + err + " ops=" + ops_s +
                   " count=" + std::to_string(f.get_n("count", 0)) + path_s() + pct_s() + until_s();
        }
        if (op == "proc.kill") {
            long long sig = f.get_n("signal", 9);
            if (sig == 0) sig = 9;
            bool found;
            std::string sname = lookup_name(SIGNAL_PAIRS, (int)sig, found);
            if (!found) sname = std::to_string(sig);
            return "proc.kill at=" + std::to_string(at()) + " actor=" + std::to_string(f.get_n("actor", 0)) +
                   " count=" + std::to_string(f.get_n("count", 0)) + " signal=" + sname + until_s();
        }
        return canon();
    }
};

struct Seed {
    unsigned long long seed = 1;
    std::vector<Event> events;

    std::string canonical() const {
        std::vector<std::pair<long long, std::string>> lines;
        for (auto& e : events) lines.push_back({e.at(), e.canon()});
        std::sort(lines.begin(), lines.end());
        std::string body = "seed=" + std::to_string(seed) + "\n";
        for (auto& l : lines) { body += l.second; body.push_back('\n'); }
        return body;
    }
    std::string hash() const {
        u64 h = FNV_OFFSET;
        std::string c = canonical();
        for (unsigned char ch : c) { h ^= ch; h *= FNV_PRIME; }
        return hex64(h);
    }
    std::string dumps() const {
        std::vector<std::pair<long long, std::string>> lines;
        for (auto& e : events) lines.push_back({e.at(), e.display()});
        std::sort(lines.begin(), lines.end());
        std::string out = "# detsim-seed v1 seed=" + std::to_string(seed) + " hash=" + hash() + "\n";
        for (auto& l : lines) { out += l.second; out.push_back('\n'); }
        return out;
    }
    std::string diff(const Seed& other) const {
        std::vector<std::string> a, b;
        for (auto& e : events) a.push_back(e.canon());
        for (auto& e : other.events) b.push_back(e.canon());
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        std::vector<std::string> out;
        if (seed != other.seed) out.push_back("seed: " + std::to_string(seed) + " -> " + std::to_string(other.seed));
        size_t i = 0, j = 0;
        while (i < a.size() && j < b.size()) {
            if (a[i] == b[j]) { i++; j++; }
            else if (a[i] < b[j]) { out.push_back("- " + a[i]); i++; }
            else { out.push_back("+ " + b[j]); j++; }
        }
        for (; i < a.size(); i++) out.push_back("- " + a[i]);
        for (; j < b.size(); j++) out.push_back("+ " + b[j]);
        if (out.empty()) out.push_back("identical (hash " + hash() + ")");
        std::string s;
        for (size_t k = 0; k < out.size(); k++) { if (k) s += "\n"; s += out[k]; }
        return s;
    }
};

long long strict_int(int lineno, const std::string& key, const std::string& v) {
    long long x;
    if (py_int(v, x)) return x;
    throw SeedError{"line " + std::to_string(lineno) + ": bad value for " + key + ": '" + v + "'"};
}

long long strict_ops(int lineno, const std::string& v) {
    long long x;
    if (py_int(v, x)) return x ? x : 15;
    std::string repl = v;
    for (auto& c : repl)
        if (c == '+') c = ',';
    long long m = 0;
    for (auto& part : split(repl, ',')) {
        if (part.empty()) continue;
        int b;
        if (lookup_int(OPS_PAIRS, part, b)) m |= b;
        else m |= strict_int(lineno, "ops", part);
    }
    return m ? m : 15;
}

bool allowed_token(const std::string& op, const std::string& k) {
    std::string key = starts_with(op, "effect.") ? "effect." : op;
    for (auto& kv : ALLOWED_TOKENS) {
        if (kv.first != key) continue;
        for (auto& t : kv.second)
            if (t == k) return true;
        return false;
    }
    return false;  // unknown op
}

bool op_known(const std::string& op) {
    std::string key = starts_with(op, "effect.") ? "effect." : op;
    for (auto& kv : ALLOWED_TOKENS)
        if (kv.first == key) return true;
    return false;
}

Seed loads(const std::string& text) {
    Seed s;
    s.seed = 0;
    bool seed_set = false;
    std::vector<std::string> raw_lines;
    {
        std::string cur;
        for (char c : text) {
            if (c == '\n') { raw_lines.push_back(cur); cur.clear(); }
            else if (c != '\r') cur.push_back(c);
        }
        if (!cur.empty()) raw_lines.push_back(cur);
    }
    int lineno = 0;
    for (auto& raw : raw_lines) {
        lineno++;
        std::string line = trim(raw);
        if (line.empty()) continue;
        if (line[0] == '#') {
            if (!seed_set) {
                auto p = line.find("seed=");
                if (p != std::string::npos) {
                    auto rest = line.substr(p + 5);
                    auto toks = split_ws(rest);
                    if (!toks.empty()) s.seed = parse_seed_val(toks[0]);
                    else s.seed = parse_seed_val(rest);
                    seed_set = true;
                }
            }
            continue;
        }
        auto tok = split_ws(line);
        if (tok[0] == "seed") {
            if (tok.size() > 1) { s.seed = parse_seed_val(tok[1]); seed_set = true; }
            continue;
        }
        std::string op = tok[0];
        if (!op_known(op)) {
            throw SeedError{"line " + std::to_string(lineno) + ": unknown event op '" + op + "'"};
        }
        Event e;
        e.op = op;
        long long ops = 15;
        bool has_at = false;
        for (size_t i = 1; i < tok.size(); i++) {
            std::string t = tok[i];
            auto eq = t.find('=');
            if (eq == std::string::npos) {
                if (starts_with(op, "effect.")) { e.f.set_s("value", t); continue; }
                throw SeedError{"line " + std::to_string(lineno) + ": token '" + t +
                                "' is not key=value (event '" + op + "')"};
            }
            std::string k = t.substr(0, eq), v = t.substr(eq + 1);
            if (!allowed_token(op, k)) {
                throw SeedError{"line " + std::to_string(lineno) + ": unknown token '" + k +
                                "' for event '" + op + "'"};
            }
            if (k == "at") {
                e.f.set_n("at", strict_int(lineno, k, v));
                has_at = true;
            } else if (k == "ms") {
                e.f.set_n("ms", strict_int(lineno, k, v));
            } else if (k == "pct") {
                long long p = strict_int(lineno, k, v);
                if (p < 0 || p > 100)
                    throw SeedError{"line " + std::to_string(lineno) + ": bad value for pct: '" + v + "'"};
                e.f.set_n("pct", p);
            } else if (k == "errno") {
                int dummy;
                if (!lookup_int(ERRNO_PAIRS, v, dummy)) strict_int(lineno, k, v);
                e.f.set_n("errno", errno_or(v));
            } else if (k == "ops") {
                ops = strict_ops(lineno, v);
            } else if (k == "count") {
                e.f.set_n("count", strict_int(lineno, k, v));
            } else if (k == "actor") {
                e.f.set_n("actor", strict_int(lineno, k, v));
            } else if (k == "until") {
                long long u = strict_int(lineno, k, v);
                if (u <= 0)
                    throw SeedError{"line " + std::to_string(lineno) + ": bad value for until: '" + v + "'"};
                e.f.set_n("until", u);
            } else if (k == "path") {
                if (v.empty())
                    throw SeedError{"line " + std::to_string(lineno) + ": empty path filter"};
                e.f.set_s("path", v);
            } else if (k == "signal") {
                int sg;
                if (lookup_int(SIGNAL_PAIRS, v, sg)) e.f.set_n("signal", sg);
                else {
                    long long sig = strict_int(lineno, k, v);
                    if (sig <= 0 || sig >= 32)
                        throw SeedError{"line " + std::to_string(lineno) + ": bad value for signal: '" + v + "'"};
                    e.f.set_n("signal", sig);
                }
            } else if (k == "value") {
                e.f.set_s("value", v);
            }
        }
        e.f.set_n("ops", ops);
        if (starts_with(op, "effect.") && !has_at) e.f.set_n("at", 0);
        s.events.push_back(e);
    }
    return s;
}

Seed load(const std::string& path) {
    std::string text;
    if (!read_file(path, text)) throw SeedError{"cannot read " + path};
    return loads(text);
}

Event random_event(Rng& rng, const std::string& kind) {
    Event e;
    e.op = kind;
    e.f.set_n("at", (long long)rng.range(1, 40));
    if (kind == "clock.jump") {
        long long vals[] = {1, 10, 100, 1000, 5000};
        e.f.set_n("ms", vals[rng.below(5)]);
    } else if (kind == "disk.errno") {
        long long vals[] = {1, 2, 5, 9, 11, 12, 16, 19, 28, 30, 32, 39, 104, 110, 4, 22, 122};
        e.f.set_n("errno", vals[rng.below(17)]);
        long long op[] = {1, 2, 4, 8, 15};
        e.f.set_n("ops", op[rng.below(5)]);
        e.f.set_n("count", rng.below(3));
    } else if (kind == "net.loss") {
        long long vals[] = {1, 10, 25, 50, 100};
        e.f.set_n("pct", vals[rng.below(5)]);
    } else if (kind == "net.delay") {
        long long vals[] = {0, 1, 5};
        e.f.set_n("ms", vals[rng.below(3)]);
    } else {
        e.f.set_n("actor", (long long)rng.range(1, 3));
    }
    return e;
}

Seed mutate(Rng& rng, const Seed& seed) {
    Seed s = seed;
    int op = (int)rng.below(8);
    const char* kinds[] = {"clock.jump", "disk.errno", "net.loss", "net.delay", "sched.pick"};
    if (op == 0 || s.events.empty()) {
        s.events.push_back(random_event(rng, kinds[rng.below(5)]));
    } else if (op == 1 && s.events.size() > 1) {
        s.events.erase(s.events.begin() + (long)rng.below(s.events.size()));
    } else if (op == 2) {
        Event& e = s.events[rng.below(s.events.size())];
        long long d[] = {-5, -2, -1, 1, 2, 5, 10};
        long long v = e.at() + d[rng.below(7)];
        e.f.set_n("at", v < 0 ? 0 : v);
    } else if (op == 3) {
        Event& e = s.events[rng.below(s.events.size())];
        if (e.op == "clock.jump" || e.op == "net.delay") {
            long long d[] = {-500, -50, -10, -1, 1, 10, 50, 500};
            long long v = e.f.get_n("ms", 0) + d[rng.below(8)];
            e.f.set_n("ms", v < 0 ? 0 : v);
        } else if (e.op == "net.loss") {
            long long vals[] = {0, 1, 5, 10, 25, 50, 75, 100};
            long long v = rng.below(9) < 8 ? vals[rng.below(8)] : (long long)rng.below(101);
            e.f.set_n("pct", v);
        } else if (e.op == "disk.errno") {
            if (rng.real() < 0.5) {
                long long vals[] = {1, 2, 5, 9, 11, 12, 16, 19, 28, 30, 32, 39, 104, 110, 4, 22, 122, 0};
                e.f.set_n("errno", vals[rng.below(18)]);
            } else {
                long long vals[] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 15};
                e.f.set_n("ops", vals[rng.below(11)]);
            }
            if (rng.real() < 0.3) {
                long long vals[] = {0, 1, 2, 3};
                e.f.set_n("count", vals[rng.below(4)]);
            }
        } else if (e.op == "sched.pick") {
            e.f.set_n("actor", (long long)rng.range(1, 5));
        }
    } else if (op == 4) {
        Event e = random_event(rng, kinds[rng.below(5)]);
        s.events.insert(s.events.begin() + (long)rng.below(s.events.size() + 1), e);
    } else if (op == 5 && s.events.size() < 24) {
        s.events.push_back(s.events[rng.below(s.events.size())]);
    } else if (op == 6) {
        unsigned long long v = (s.seed ^ (1ULL << rng.below(32)));
        s.seed = v ? v : 1;
    } else {
        Event& e = s.events[rng.below(s.events.size())];
        if (e.op == "sched.pick") e.f.set_n("actor", (long long)rng.range(1, 4));
    }
    return s;
}

Seed frombytes_legacy(const std::vector<unsigned char>& b) {
    const char* errn[] = {"", "EIO", "ENOSPC", "EACCES", "EPERM", "ENXIO", "EINTR", "EBUSY",
                          "EROFS", "ENOMEM", "EFBIG"};
    int err_idx = b[0] % 11;
    int at = b[1];
    int ops = (b[2] & 15);
    if (ops == 0) ops = 15;
    int jump_ms = b[3] * 4;
    int jump_at = b[4];
    int loss = b[5] % 101;
    int delay = b[6] / 16;
    int fault_at = b[7] ? b[7] : 1;
    u64 seed = 0;
    for (int i = 7; i >= 0; i--) seed = (seed << 8) | b[8 + i];
    if (seed == 0) seed = 1;
    Seed s;
    s.seed = seed;
    if (err_idx) {
        Event e;
        e.op = "disk.errno";
        e.f.set_n("at", at ? at : fault_at);
        int x;
        e.f.set_n("errno", lookup_int(ERRNO_PAIRS, std::string(errn[err_idx]), x) ? x : 0);
        e.f.set_n("ops", ops);
        s.events.push_back(e);
    }
    if (jump_ms && jump_at) {
        Event e;
        e.op = "clock.jump";
        e.f.set_n("at", jump_at);
        e.f.set_n("ms", jump_ms);
        s.events.push_back(e);
    }
    if (loss) {
        Event e;
        e.op = "net.loss";
        e.f.set_n("at", fault_at);
        e.f.set_n("pct", loss);
        s.events.push_back(e);
    }
    if (delay) {
        Event e;
        e.op = "net.delay";
        e.f.set_n("at", fault_at);
        e.f.set_n("ms", delay);
        s.events.push_back(e);
    }
    return s;
}

std::string json_str(const std::string& s) { return "\"" + json_escape(s) + "\""; }

}  // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 2) {
            std::printf("usage: seed_twin hash|show|diff|mutate|frombytes|json ...\n");
            return 2;
        }
        std::string cmd = argv[1];
        if (cmd == "hash" && argc == 3) {
            std::printf("%s\n", load(argv[2]).hash().c_str());
        } else if (cmd == "show" && argc == 3) {
            std::string c = load(argv[2]).canonical();
            std::fwrite(c.data(), 1, c.size(), stdout);
        } else if (cmd == "diff" && argc == 4) {
            std::string d = load(argv[2]).diff(load(argv[3]));
            std::printf("%s\n", d.c_str());
        } else if (cmd == "mutate" && argc >= 4 && std::string(argv[3]) == "--rng") {
            Seed s = load(argv[2]);
            Rng rng(std::strtoull(argv[4], nullptr, 10));
            Seed m = mutate(rng, s);
            std::string out = (argc > 6 && std::string(argv[5]) == "--out") ? argv[6] : "";
            if (!out.empty()) {
                write_file(out, m.dumps());
                std::printf("%s hash=%s\n", out.c_str(), m.hash().c_str());
            } else {
                std::string d = m.dumps();
                std::fwrite(d.data(), 1, d.size(), stdout);
            }
        } else if (cmd == "frombytes" && argc == 3) {
            std::string hex = argv[2];
            std::vector<unsigned char> b;
            for (size_t i = 0; i + 1 < hex.size(); i += 2) {
                b.push_back((unsigned char)std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16));
            }
            while (b.size() < 16) b.push_back(0);
            std::string d = frombytes_legacy(b).dumps();
            std::fwrite(d.data(), 1, d.size(), stdout);
        } else if (cmd == "save" && argc == 4) {
            Seed s = load(argv[2]);
            write_file(argv[3], s.dumps());
        } else if (cmd == "json" && argc == 3) {
            Seed s = load(argv[2]);
            std::string out = "{\"seed\": " + std::to_string(s.seed) + ", \"hash\": " + json_str(s.hash()) +
                              ", \"events\": [";
            for (size_t i = 0; i < s.events.size(); i++) {
                if (i) out += ", ";
                out += json_str(s.events[i].canon());
            }
            out += "]}";
            std::printf("%s\n", out.c_str());
        } else {
            std::printf("usage: seed_twin hash|show|diff|mutate|frombytes|json ...\n");
            return 2;
        }
        return 0;
    } catch (const SeedError& e) {
        std::fprintf(stderr, "world-balance: %s\n", e.msg.c_str());
        return 2;
    }
}

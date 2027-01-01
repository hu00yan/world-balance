// wb_util.hpp — header-only helpers shared by the C++ tool ports
// (cluster simulator, seed twin, formal differential drivers, qemu/raft
// coordinators, K8s operator). Builds with FTLC only.
#pragma once

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>
#include <dirent.h>

namespace wbu {

using u64 = uint64_t;
using i64 = int64_t;

inline std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace((unsigned char)s[a])) a++;
    while (b > a && std::isspace((unsigned char)s[b - 1])) b--;
    return s.substr(a, b - a);
}

inline std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == '\n') { out.push_back(cur); cur.clear(); }
        else if (c != '\r') cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (std::isspace((unsigned char)c)) { if (!cur.empty()) { out.push_back(cur); cur.clear(); } }
        else cur.push_back(c);
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

inline std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur.push_back(c);
    }
    out.push_back(cur);
    return out;
}

inline bool starts_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
inline bool ends_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
inline bool contains(const std::string& s, const std::string& p) {
    return s.find(p) != std::string::npos;
}

inline bool read_file(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}

inline bool write_file(const std::string& path, const std::string& data) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = data.empty() || std::fwrite(data.data(), 1, data.size(), f) == data.size();
    std::fclose(f);
    return ok;
}

inline bool path_exists(const std::string& p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0;
}
inline bool is_dir(const std::string& p) {
    struct stat st;
    return ::stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
inline bool make_dirs(const std::string& p) {
    if (p.empty()) return true;
    if (is_dir(p)) return true;
    std::string cur;
    size_t i = 0;
    if (p[0] == '/') { cur = "/"; i = 1; }
    while (i <= p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        if (j > i) {
            if (!cur.empty() && cur.back() != '/') cur += "/";
            cur += p.substr(i, j - i);
            ::mkdir(cur.c_str(), 0755);
        }
        i = j + 1;
    }
    return is_dir(p);
}
inline bool remove_file(const std::string& p) { return ::unlink(p.c_str()) == 0; }

inline std::string dir_name(const std::string& p) {
    size_t i = p.find_last_of('/');
    if (i == std::string::npos) return ".";
    if (i == 0) return "/";
    return p.substr(0, i);
}
inline std::string base_name(const std::string& p) {
    size_t i = p.find_last_of('/');
    return i == std::string::npos ? p : p.substr(i + 1);
}
inline std::string join_path(const std::string& a, const std::string& b) {
    if (b.empty()) return a;
    if (b[0] == '/') return b;
    if (a.empty()) return b;
    return a.back() == '/' ? a + b : a + "/" + b;
}
inline std::string cwd_str() {
    char buf[4096];
    if (!::getcwd(buf, sizeof buf)) return ".";
    return buf;
}
inline std::string home_dir() {
    const char* h = std::getenv("HOME");
    return h ? h : ".";
}
inline std::string exe_dir() {
    char buf[4096];
    ssize_t n = ::readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n <= 0) return cwd_str();
    buf[n] = 0;
    return dir_name(buf);
}
inline std::string which(const std::string& name) {
    if (name.find('/') != std::string::npos) return path_exists(name) ? name : "";
    const char* p = std::getenv("PATH");
    if (!p) return "";
    for (const auto& d : split(p, ':')) {
        std::string full = join_path(d.empty() ? "." : d, name);
        struct stat st;
        if (::stat(full.c_str(), &st) == 0 && (st.st_mode & 0111)) return full;
    }
    return "";
}
inline std::vector<std::string> list_dir(const std::string& path, const std::string& suffix = "") {
    std::vector<std::string> out;
    DIR* d = ::opendir(path.c_str());
    if (!d) return out;
    while (struct dirent* e = ::readdir(d)) {
        std::string n = e->d_name;
        if (n == "." || n == "..") continue;
        if (!suffix.empty() && !ends_with(n, suffix)) continue;
        out.push_back(n);
    }
    ::closedir(d);
    std::sort(out.begin(), out.end());
    return out;
}

inline std::string json_escape(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 2);
    for (unsigned char c : s) {
        switch (c) {
            case '"': o += "\\\""; break;
            case '\\': o += "\\\\"; break;
            case '\n': o += "\\n"; break;
            case '\r': o += "\\r"; break;
            case '\t': o += "\\t"; break;
            default:
                if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    o += b;
                } else o.push_back((char)c);
        }
    }
    return o;
}

// Minimal JSON value: object (ordered keys via vector of pairs), array, string, number, bool, null.
struct Json {
    enum Kind { Null, Bool, Num, Str, Arr, Obj } kind = Null;
    bool b = false;
    double num = 0;
    bool is_int = false;
    i64 inum = 0;
    std::string str;
    std::vector<Json> arr;
    std::vector<std::pair<std::string, Json>> obj;

    Json() {}
    static Json null() { return Json(); }
    static Json boolean(bool v) { Json j; j.kind = Bool; j.b = v; return j; }
    static Json integer(i64 v) { Json j; j.kind = Num; j.num = (double)v; j.is_int = true; j.inum = v; return j; }
    static Json number(double v) { Json j; j.kind = Num; j.num = v; return j; }
    static Json string(const std::string& s) { Json j; j.kind = Str; j.str = s; return j; }
    static Json array() { Json j; j.kind = Arr; return j; }
    static Json object() { Json j; j.kind = Obj; return j; }

    bool is_null() const { return kind == Null; }
    bool is_obj() const { return kind == Obj; }
    bool is_arr() const { return kind == Arr; }
    bool is_str() const { return kind == Str; }
    bool is_num() const { return kind == Num; }
    bool is_bool() const { return kind == Bool; }

    void set(const std::string& k, const Json& v) {
        if (kind != Obj) { kind = Obj; }
        for (auto& kv : obj) if (kv.first == k) { kv.second = v; return; }
        obj.push_back({k, v});
    }
    void push(const Json& v) { if (kind != Arr) kind = Arr; arr.push_back(v); }
    const Json* get(const std::string& k) const {
        if (kind != Obj) return nullptr;
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    const Json& at(const std::string& k) const {
        static Json nil;
        const Json* p = get(k);
        return p ? *p : nil;
    }
    i64 i64_or(i64 d = 0) const { return kind == Num ? (is_int ? inum : (i64)num) : d; }
    double num_or(double d = 0) const { return kind == Num ? num : d; }
    std::string str_or(const std::string& d = "") const { return kind == Str ? str : d; }
    bool bool_or(bool d = false) const { return kind == Bool ? b : d; }

    std::string dump() const {
        switch (kind) {
            case Null: return "null";
            case Bool: return b ? "true" : "false";
            case Num: {
                if (is_int) return std::to_string(inum);
                char buf[64];
                std::snprintf(buf, sizeof buf, "%.17g", num);
                return buf;
            }
            case Str: return "\"" + json_escape(str) + "\"";
            case Arr: {
                std::string o = "[";
                for (size_t i = 0; i < arr.size(); i++) {
                    if (i) o += ",";
                    o += arr[i].dump();
                }
                return o + "]";
            }
            case Obj: {
                std::string o = "{";
                for (size_t i = 0; i < obj.size(); i++) {
                    if (i) o += ",";
                    o += "\"" + json_escape(obj[i].first) + "\":" + obj[i].second.dump();
                }
                return o + "}";
            }
        }
        return "null";
    }
};

struct JsonParser {
    const std::string& s;
    size_t i = 0;
    explicit JsonParser(const std::string& str) : s(str) {}
    void ws() {
        while (i < s.size() && std::isspace((unsigned char)s[i])) i++;
    }
    bool parse_value(Json& out) {
        ws();
        if (i >= s.size()) return false;
        char c = s[i];
        if (c == '{') return parse_obj(out);
        if (c == '[') return parse_arr(out);
        if (c == '"') { std::string v; if (!parse_str(v)) return false; out = Json::string(v); return true; }
        if (c == 't' && s.compare(i, 4, "true") == 0) { i += 4; out = Json::boolean(true); return true; }
        if (c == 'f' && s.compare(i, 5, "false") == 0) { i += 5; out = Json::boolean(false); return true; }
        if (c == 'n' && s.compare(i, 4, "null") == 0) { i += 4; out = Json::null(); return true; }
        if (c == '-' || std::isdigit((unsigned char)c)) return parse_num(out);
        return false;
    }
    bool parse_num(Json& out) {
        size_t start = i;
        if (s[i] == '-') i++;
        bool isint = true;
        while (i < s.size() && std::isdigit((unsigned char)s[i])) i++;
        if (i < s.size() && s[i] == '.') { isint = false; i++; while (i < s.size() && std::isdigit((unsigned char)s[i])) i++; }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            isint = false; i++;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
            while (i < s.size() && std::isdigit((unsigned char)s[i])) i++;
        }
        std::string t = s.substr(start, i - start);
        if (isint) {
            errno = 0;
            char* end = nullptr;
            long long v = std::strtoll(t.c_str(), &end, 10);
            if (errno == 0 && end && *end == 0) { out = Json::integer((i64)v); return true; }
        }
        out = Json::number(std::strtod(t.c_str(), nullptr));
        return true;
    }
    bool parse_str(std::string& out) {
        if (s[i] != '"') return false;
        i++;
        out.clear();
        while (i < s.size()) {
            char c = s[i++];
            if (c == '"') return true;
            if (c == '\\') {
                if (i >= s.size()) return false;
                char e = s[i++];
                switch (e) {
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'u': {
                        if (i + 4 > s.size()) return false;
                        unsigned cp = (unsigned)std::strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                        i += 4;
                        if (cp < 0x80) out.push_back((char)cp);
                        else if (cp < 0x800) {
                            out.push_back((char)(0xC0 | (cp >> 6)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        } else {
                            out.push_back((char)(0xE0 | (cp >> 12)));
                            out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                            out.push_back((char)(0x80 | (cp & 0x3F)));
                        }
                        break;
                    }
                    default: out.push_back(e);
                }
            } else out.push_back(c);
        }
        return false;
    }
    bool parse_arr(Json& out) {
        i++;
        out = Json::array();
        ws();
        if (i < s.size() && s[i] == ']') { i++; return true; }
        while (true) {
            Json v;
            if (!parse_value(v)) return false;
            out.push(v);
            ws();
            if (i >= s.size()) return false;
            if (s[i] == ',') { i++; continue; }
            if (s[i] == ']') { i++; return true; }
            return false;
        }
    }
    bool parse_obj(Json& out) {
        i++;
        out = Json::object();
        ws();
        if (i < s.size() && s[i] == '}') { i++; return true; }
        while (true) {
            ws();
            std::string k;
            if (!parse_str(k)) return false;
            ws();
            if (i >= s.size() || s[i] != ':') return false;
            i++;
            Json v;
            if (!parse_value(v)) return false;
            out.set(k, v);
            ws();
            if (i >= s.size()) return false;
            if (s[i] == ',') { i++; continue; }
            if (s[i] == '}') { i++; return true; }
            return false;
        }
    }
};

inline bool json_parse(const std::string& text, Json& out) {
    JsonParser p(text);
    if (!p.parse_value(out)) return false;
    p.ws();
    return p.i == text.size();
}

// ---- process helpers -------------------------------------------------------
inline std::string shell_quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) {
        if (c == '\'') o += "'\\''";
        else o.push_back(c);
    }
    o += "'";
    return o;
}

inline int run_capture(const std::vector<std::string>& argv, std::string& out,
                       const std::string& cwd = "", const std::vector<std::string>& stdin_lines = {}) {
    int pfd[2], pif[2];
    if (::pipe(pfd) != 0) return -1;
    if (::pipe(pif) != 0) return -1;
    pid_t pid = ::fork();
    if (pid == 0) {
        if (!cwd.empty()) { if (::chdir(cwd.c_str()) != 0) _exit(127); }
        ::dup2(pif[0], 0);
        ::dup2(pfd[1], 1);
        ::dup2(pfd[1], 2);
        ::close(pif[0]); ::close(pif[1]);
        ::close(pfd[0]); ::close(pfd[1]);
        std::vector<char*> cargs;
        for (auto& a : argv) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    ::close(pif[0]);
    ::close(pfd[1]);
    std::string input;
    for (auto& l : stdin_lines) { input += l; input += "\n"; }
    if (!input.empty()) {
        size_t off = 0;
        while (off < input.size()) {
            ssize_t w = ::write(pif[1], input.data() + off, input.size() - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
    }
    ::close(pif[1]);
    out.clear();
    char buf[8192];
    ssize_t n;
    while ((n = ::read(pfd[0], buf, sizeof buf)) > 0) out.append(buf, n);
    ::close(pfd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

inline int run_inherit(const std::vector<std::string>& argv, const std::string& cwd = "") {
    pid_t pid = ::fork();
    if (pid == 0) {
        if (!cwd.empty()) { if (::chdir(cwd.c_str()) != 0) _exit(127); }
        std::vector<char*> cargs;
        for (auto& a : argv) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

// ---- hashing ---------------------------------------------------------------
constexpr u64 FNV_OFFSET = 0xcbf29ce484222325ULL;
constexpr u64 FNV_PRIME = 0x100000001b3ULL;

inline u64 fnv1a64(const std::string& s, u64 h = FNV_OFFSET) {
    for (unsigned char c : s) { h ^= c; h *= FNV_PRIME; }
    return h;
}
inline std::string hex64(u64 v) {
    char b[24];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

inline u64 splitmix64(u64 x) {
    x += 0x9e3779b97f4a7c15ULL;
    u64 z = x;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

// Deterministic PRNG for tool ports (splitmix64-based).
struct Rng {
    u64 state;
    explicit Rng(u64 seed) : state(seed) {}
    u64 next() { state = splitmix64(state); return state; }
    u64 below(u64 n) { return n == 0 ? 0 : next() % n; }
    u64 range(u64 lo, u64 hi) { return lo + below(hi - lo); }
    double real() { return (double)(next() >> 11) * (1.0 / 9007199254740992.0); }
};

// Small SHA-256 (FIPS 180-4) for trace hashes and stream digests.
namespace sha256_impl {
struct Ctx {
    uint32_t h[8];
    uint64_t len = 0;
    unsigned char buf[64];
    size_t n = 0;
};
inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
inline void compress(Ctx& c, const unsigned char* p) {
    static const uint32_t K[64] = {
        0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
        0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
        0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
        0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
        0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
        0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
        0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
        0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[i*4] << 24) | ((uint32_t)p[i*4+1] << 16) | ((uint32_t)p[i*4+2] << 8) | p[i*4+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rotr(w[i-15],7) ^ rotr(w[i-15],18) ^ (w[i-15] >> 3);
        uint32_t s1 = rotr(w[i-2],17) ^ rotr(w[i-2],19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a=c.h[0],b=c.h[1],cc=c.h[2],d=c.h[3],e=c.h[4],f=c.h[5],g=c.h[6],hh=c.h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rotr(e,6) ^ rotr(e,11) ^ rotr(e,25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + K[i] + w[i];
        uint32_t S0 = rotr(a,2) ^ rotr(a,13) ^ rotr(a,22);
        uint32_t maj = (a & b) ^ (a & cc) ^ (b & cc);
        uint32_t t2 = S0 + maj;
        hh = g; g = f; f = e; e = d + t1; d = cc; cc = b; b = a; a = t1 + t2;
    }
    c.h[0]+=a; c.h[1]+=b; c.h[2]+=cc; c.h[3]+=d; c.h[4]+=e; c.h[5]+=f; c.h[6]+=g; c.h[7]+=hh;
}
inline void init(Ctx& c) {
    c.h[0]=0x6a09e667; c.h[1]=0xbb67ae85; c.h[2]=0x3c6ef372; c.h[3]=0xa54ff53a;
    c.h[4]=0x510e527f; c.h[5]=0x9b05688c; c.h[6]=0x1f83d9ab; c.h[7]=0x5be0cd19;
    c.len = 0; c.n = 0;
}
inline void update(Ctx& c, const unsigned char* p, size_t len) {
    c.len += len;
    while (len > 0) {
        size_t take = std::min(len, (size_t)(64 - c.n));
        std::memcpy(c.buf + c.n, p, take);
        c.n += take; p += take; len -= take;
        if (c.n == 64) { compress(c, c.buf); c.n = 0; }
    }
}
inline std::string final_hex(Ctx& c) {
    uint64_t bits = c.len * 8;
    unsigned char pad = 0x80;
    update(c, &pad, 1);
    unsigned char zero = 0;
    while (c.n != 56) update(c, &zero, 1);
    unsigned char lenb[8];
    for (int i = 0; i < 8; i++) lenb[i] = (unsigned char)(bits >> (56 - 8*i));
    update(c, lenb, 8);
    std::string out;
    for (int i = 0; i < 8; i++) {
        char b[16];
        std::snprintf(b, sizeof b, "%08x", c.h[i]);
        out += b;
    }
    return out;
}
}  // namespace sha256_impl

inline std::string sha256_hex(const std::string& data) {
    sha256_impl::Ctx c;
    sha256_impl::init(c);
    sha256_impl::update(c, (const unsigned char*)data.data(), data.size());
    return sha256_impl::final_hex(c);
}

}  // namespace wbu

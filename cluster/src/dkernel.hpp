// dkernel.hpp — deterministic kernel pieces shared by every node in the
// multi-node lockstep simulator (ported from the Go internal/dkernel package).
// Seeded SplitMix64 stream, FNV-1a 64 + SHA-256 trace hash.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../../tools/wb_util.hpp"

namespace dkernel {

using u64 = uint64_t;

constexpr u64 FNVOffset = 0xcbf29ce484222325ULL;
constexpr u64 FNVPrime = 0x100000001b3ULL;

inline u64 SplitMix64(u64 x) {
    x += 0x9e3779b97f4a7c15ULL;
    u64 z = x;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

struct Stream {
    u64 base;
    u64 ctr = 0;
    Stream(u64 seed, int node, u64 domain) {
        base = SplitMix64(seed ^ (u64(node) + 1) * 0x9e3779b97f4a7c15ULL ^ domain * 0xd6e8feb86659fd93ULL);
    }
    u64 Next() {
        ctr++;
        return SplitMix64(base + ctr * 0x9e3779b97f4a7c15ULL);
    }
    u64 Intn(u64 n) {
        if (n == 0) return 0;
        return Next() % n;
    }
    u64 Seed() const { return base; }
};

using wbu::sha256_hex;

struct Trace {
    std::vector<std::string> lines;
    u64 fnv = FNVOffset;
    std::string sha_data;

    void Add(const std::string& line) {
        lines.push_back(line);
        std::string b = line;
        b.push_back('\n');
        for (unsigned char c : b) {
            fnv ^= (u64)c;
            fnv *= FNVPrime;
        }
        sha_data += b;
    }
    u64 FNV() const { return fnv; }
    std::string SHA256() const { return sha256_hex(sha_data); }
    std::string Text() const {
        std::string out;
        for (const auto& l : lines) {
            out += l;
            out.push_back('\n');
        }
        return out;
    }
};

// Fixed little-endian u64 helpers.
inline void PutU64(unsigned char* b, u64 v) {
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(v >> (8 * i));
}
inline u64 GetU64(const unsigned char* b) {
    u64 v = 0;
    for (int i = 0; i < 8; i++) v |= (u64)b[i] << (8 * i);
    return v;
}

}  // namespace dkernel

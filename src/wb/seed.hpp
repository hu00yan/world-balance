// seed.hpp — detsim-seed v1 model: events, canonical form, FNV-1a hash, mutate.
#pragma once
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace wb {

struct Event {
    std::string op;
    long long at = 1;
    long long ms = 0;
    long long pct = 0;
    long long errno_v = 0;
    long long ops = 15;
    long long count = 0;
    long long actor = 0;
    long long until = 0;     // window end: active for at <= seq < until (0 = open-ended)
    long long signal = 0;    // proc.kill: signal number (0 = SIGKILL)
    std::string path;        // disk.errno: path filter (glob), empty = any path
    std::string value;
    bool has_value = false;

    std::string canon() const;
    std::string display() const;
};

struct Seed {
    long long seed = 1;
    std::vector<Event> events;
    // A seed file that names an unknown event or an unknown token is rejected: `ok`
    // is false, `error` says where, and `events` is empty so nothing is injected.
    bool ok = true;
    std::string error;

    static Seed loads(const std::string& text);
    static Seed load(const std::string& path);

    std::string canonical() const;
    std::string hash() const;
    std::string dumps() const;
    bool save(const std::string& path) const;
    std::string diff(const Seed& other) const;
};

std::vector<std::string> split_ws(const std::string& s);
std::string fnv1a_hex(const std::string& s);
long long seed_num(const std::string& v);
long long seed_errno(const std::string& v);
long long seed_ops(const std::string& v);
long long seed_signal(const std::string& v);
std::string signal_name(long long n);
std::string errno_name(long long n);

Seed mutate(std::mt19937_64& rng, const Seed& s);
Event random_event(std::mt19937_64& rng, const std::string& kind);
Seed frombytes_legacy(const std::vector<unsigned char>& b);

}  // namespace wb

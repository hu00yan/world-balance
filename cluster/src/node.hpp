// node.hpp — deterministic node state machine (ported from Go internal/node).
// Never reads wall time or the OS RNG: every timestamp comes from the shared
// logical clock in StepIn.at, every draw from the seeded stream.
#pragma once

#include "dkernel.hpp"
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace node {

using u64 = uint64_t;
using i64 = int64_t;

struct Msg {
    int src = 0;
    int dst = 0;
    u64 req_seq = 0;
    u64 pkt = 0;
    std::string kind;
    u64 payload = 0;
};

struct Wire {
    int dst = 0;
    u64 pkt = 0;
    i64 delay_ns = 0;
    Msg msg;
};

inline const char* KindInit = "init";
inline const char* KindTimer = "timer";
inline const char* KindMsg = "msg";
inline const char* KindStop = "stop";

struct StepIn {
    i64 at = 0;
    std::string kind;
    Msg msg;
    bool has_msg = false;
};

struct StepOut {
    std::vector<Wire> wires;
    i64 timer_at = 0;
    bool done = false;
};

struct Config {
    u64 seed = 0;
    int id = 0;
    int n = 0;
    i64 end_ns = 0;
};

inline i64 NetworkDelayNs(u64 seed, int src, int dst, u64 pkt) {
    u64 r = dkernel::SplitMix64(seed * 1000003ULL + (u64)src * 1009ULL + (u64)dst * 7919ULL + pkt);
    return 200000 + (i64)(r % 600000ULL);
}

inline bool NetworkDrop(u64 seed, int src, int dst, u64 pkt) {
    u64 r = dkernel::SplitMix64(seed * 1000003ULL + (u64)src * 1009ULL + (u64)dst * 7919ULL + pkt + 0x9e3779b97f4a7c15ULL);
    return r % 5 == 0;
}

inline std::string itoa(i64 v) {
    char b[32];
    std::snprintf(b, sizeof b, "%lld", (long long)v);
    return b;
}

inline std::string formatTime(i64 at, int id) {
    return itoa(at) + "|" + itoa((i64)id) + "|";
}

inline std::string fmt16(u64 v) {
    char b[32];
    std::snprintf(b, sizeof b, "%016llx", (unsigned long long)v);
    return b;
}

struct Node {
    Config cfg;
    dkernel::Stream rng;
    u64 state = 0;
    u64 reqSeq = 0;
    u64 pkt = 0;
    i64 timer = 0;
    bool done = false;
    dkernel::Trace trace;

    explicit Node(Config c)
        : cfg(c),
          rng(c.seed, c.id, 0x11),
          state(dkernel::SplitMix64(c.seed ^ (u64)c.id * 0x9e3779b97f4a7c15ULL)) {}

    void log(i64 at, const std::string& rest) {
        trace.Add(formatTime(at, cfg.id) + rest);
    }

    i64 firstTimer(i64 from) {
        return from + 1000000 + (i64)rng.Intn(200000);
    }

    StepOut Step(const StepIn& in) {
        log(in.at, "EV " + in.kind);
        StepOut out;
        if (in.kind == KindInit) {
            char b[256];
            std::snprintf(b, sizeof b, "START seed=%llu node=%d n=%d", (unsigned long long)cfg.seed, cfg.id, cfg.n);
            log(in.at, b);
            timer = firstTimer(in.at);
            out.timer_at = timer;
            return out;
        }
        if (in.kind == KindStop) {
            log(in.at, "STOP state=" + fmt16(state));
            done = true;
            out.done = true;
            return out;
        }
        if (in.kind == KindTimer) {
            if (in.at >= cfg.end_ns) {
                log(in.at, "END state=" + fmt16(state));
                done = true;
                out.done = true;
                return out;
            }
            for (int i = 0; i < 3; i++) {
                u64 x = rng.Next();
                state = dkernel::SplitMix64(state ^ x);
                char b[128];
                std::snprintf(b, sizeof b, "RNG %016llx state=%016llx", (unsigned long long)x, (unsigned long long)state);
                log(in.at, b);
            }
            int dst = (cfg.id + 1) % cfg.n;
            reqSeq++;
            pkt++;
            u64 payload = dkernel::SplitMix64(state ^ reqSeq ^ (u64)cfg.id);
            state = dkernel::SplitMix64(state ^ payload);
            Msg msg;
            msg.src = cfg.id;
            msg.dst = dst;
            msg.req_seq = reqSeq;
            msg.pkt = pkt;
            msg.kind = "REQ";
            msg.payload = payload;
            {
                char b[256];
                std::snprintf(b, sizeof b, "TX pkt=%llu seq=%llu dst=%d p=%016llx state=%016llx",
                              (unsigned long long)pkt, (unsigned long long)reqSeq, dst,
                              (unsigned long long)payload, (unsigned long long)state);
                log(in.at, b);
            }
            Wire w;
            w.dst = dst;
            w.pkt = pkt;
            w.delay_ns = NetworkDelayNs(cfg.seed, cfg.id, dst, pkt);
            w.msg = msg;
            out.wires.push_back(w);
            timer = firstTimer(in.at);
            out.timer_at = timer;
            return out;
        }
        if (in.kind == KindMsg) {
            if (!in.has_msg) return out;
            const Msg& m = in.msg;
            {
                char b[256];
                std::snprintf(b, sizeof b, "RX %s from=%d seq=%llu pkt=%llu p=%016llx",
                              m.kind.c_str(), m.src, (unsigned long long)m.req_seq,
                              (unsigned long long)m.pkt, (unsigned long long)m.payload);
                log(in.at, b);
            }
            state = dkernel::SplitMix64(state ^ m.payload ^ m.req_seq);
            if (m.kind == "REQ") {
                pkt++;
                u64 payload = dkernel::SplitMix64(state ^ pkt);
                {
                    char b[256];
                    std::snprintf(b, sizeof b, "ACK seq=%llu pkt=%llu p=%016llx state=%016llx",
                                  (unsigned long long)m.req_seq, (unsigned long long)pkt,
                                  (unsigned long long)payload, (unsigned long long)state);
                    log(in.at, b);
                }
                Msg ack;
                ack.src = cfg.id;
                ack.dst = m.src;
                ack.req_seq = m.req_seq;
                ack.pkt = pkt;
                ack.kind = "ACK";
                ack.payload = payload;
                Wire w;
                w.dst = m.src;
                w.pkt = pkt;
                w.delay_ns = NetworkDelayNs(cfg.seed, cfg.id, m.src, pkt);
                w.msg = ack;
                out.wires.push_back(w);
                return out;
            }
            {
                char b[128];
                std::snprintf(b, sizeof b, "ACKED seq=%llu state=%016llx",
                              (unsigned long long)m.req_seq, (unsigned long long)state);
                log(in.at, b);
            }
            return out;
        }
        out.timer_at = timer;
        return out;
    }

    dkernel::Trace* Trace() { return &trace; }
};

}  // namespace node

// sim.hpp — single shared-clock scheduler (ported from Go internal/sim).
#pragma once

#include "node.hpp"
#include <cstdint>
#include <queue>
#include <vector>

namespace sim {

using u64 = uint64_t;
using i64 = int64_t;

struct Actor {
    virtual node::StepOut Step(const node::StepIn& in) = 0;
    virtual ~Actor() {}
};

struct Stats {
    int steps = 0;
    int sent = 0;
    int delivered = 0;
    int dropped = 0;
    i64 end_time_ns = 0;
};

struct Fault {
    int node = -1;
    int pct = 100;
    i64 from_ns = 0;
    i64 to_ns = 0;
};

enum EvKind { evTimer = 0, evMsg = 1 };

struct Event {
    i64 at = 0;
    u64 tie = 0;
    int kind = evTimer;
    int dst = 0;
    node::Msg msg;
};

struct EvCmp {
    bool operator()(const Event& a, const Event& b) const {
        if (a.at != b.at) return a.at > b.at;
        return a.tie > b.tie;
    }
};

constexpr u64 faultSalt = 0x51ed270bULL;

inline bool faultDrop(u64 seed, int src, int dst, u64 pkt, i64 at, const Fault& f) {
    if (f.node < 0 || src != f.node || f.pct <= 0 || at < f.from_ns || at >= f.to_ns) return false;
    u64 r = dkernel::SplitMix64(seed * 1000003ULL + (u64)src * 1009ULL + (u64)dst * 7919ULL + pkt + faultSalt);
    return (int)(r % 100) < f.pct;
}

struct Scheduler {
    u64 seed = 0;
    int n = 0;
    i64 end_ns = 0;
    std::vector<Actor*> actors;
    Fault fault;
    std::priority_queue<Event, std::vector<Event>, EvCmp> h;
    u64 tie = 0;
    Stats stats;

    Scheduler(u64 s, int nn, i64 en, std::vector<Actor*> a) : seed(s), n(nn), end_ns(en), actors(std::move(a)) {}

    void push(Event e) {
        if (e.at >= end_ns) return;
        tie++;
        e.tie = tie;
        h.push(e);
    }

    void emit(i64 at, int src, const std::vector<node::Wire>& outs) {
        for (const auto& w : outs) {
            stats.sent++;
            if (node::NetworkDrop(seed, src, w.dst, w.pkt) || faultDrop(seed, src, w.dst, w.pkt, at, fault)) {
                stats.dropped++;
                continue;
            }
            Event e;
            e.at = at + w.delay_ns;
            e.kind = evMsg;
            e.dst = w.dst;
            e.msg = w.msg;
            push(e);
        }
    }

    Stats Run() {
        for (size_t i = 0; i < actors.size(); i++) {
            node::StepIn in;
            in.at = 0;
            in.kind = node::KindInit;
            node::StepOut out = actors[i]->Step(in);
            stats.steps++;
            if (out.timer_at > 0) {
                Event e;
                e.at = out.timer_at;
                e.kind = evTimer;
                e.dst = (int)i;
                push(e);
            }
            emit(0, (int)i, out.wires);
        }
        while (!h.empty()) {
            Event e = h.top();
            h.pop();
            if (e.at >= end_ns) break;
            if (e.kind == evTimer) {
                node::StepIn in;
                in.at = e.at;
                in.kind = node::KindTimer;
                node::StepOut out = actors[e.dst]->Step(in);
                stats.steps++;
                if (out.done) continue;
                if (out.timer_at > 0) {
                    Event ne;
                    ne.at = out.timer_at;
                    ne.kind = evTimer;
                    ne.dst = e.dst;
                    push(ne);
                }
                emit(e.at, e.dst, out.wires);
            } else {
                node::StepIn in;
                in.at = e.at;
                in.kind = node::KindMsg;
                in.msg = e.msg;
                in.has_msg = true;
                node::StepOut out = actors[e.dst]->Step(in);
                stats.steps++;
                stats.delivered++;
                if (!out.done) {
                    if (out.timer_at > 0) {
                        Event ne;
                        ne.at = out.timer_at;
                        ne.kind = evTimer;
                        ne.dst = e.dst;
                        push(ne);
                    }
                    emit(e.at, e.dst, out.wires);
                }
            }
        }
        for (auto* a : actors) {
            node::StepIn in;
            in.at = end_ns;
            in.kind = node::KindStop;
            a->Step(in);
            stats.steps++;
        }
        stats.end_time_ns = end_ns;
        return stats;
    }
};

}  // namespace sim

// lockstep_test.cpp — ported Go unit tests for the lockstep node kernel.
// Vectors are the same constants proved in formal/Lockstep.lean
// (lockstep_vector_*): if either side changes, one of the two tests fails.
#include "node.hpp"
#include "sim.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace node;

namespace {

int failures = 0;

void expect_eq_u64(const char* what, u64 got, u64 want) {
    if (got != want) {
        std::printf("FAIL %s got=%016llx want=%016llx\n", what, (unsigned long long)got,
                    (unsigned long long)want);
        failures++;
    }
}

u64 streamAt(u64 seed, int nd, u64 domain, int ctr) {
    dkernel::Stream st(seed, nd, domain);
    u64 x = 0;
    for (int i = 0; i <= ctr; i++) x = st.Next();
    return x;
}

struct LocalActor : sim::Actor {
    Node* n;
    explicit LocalActor(Node* nd) : n(nd) {}
    StepOut Step(const StepIn& in) override { return n->Step(in); }
};

std::pair<std::vector<u64>, std::vector<int>> run_sim(u64 seed, int n, i64 end_ns) {
    std::vector<Node*> nodes;
    std::vector<sim::Actor*> actors;
    for (int i = 0; i < n; i++) {
        nodes.push_back(new Node(Config{seed, i, n, end_ns}));
        actors.push_back(new LocalActor(nodes.back()));
    }
    sim::Scheduler(seed, n, end_ns, actors).Run();
    std::vector<u64> hashes;
    std::vector<int> events;
    for (auto* nd : nodes) {
        hashes.push_back(nd->Trace()->FNV());
        events.push_back((int)nd->Trace()->lines.size());
    }
    return {hashes, events};
}

void test_vectors() {
    struct RV { u64 seed, domain; int node, ctr; u64 want; };
    RV rng[] = {
        {7, 17, 1, 0, 0xb2cd69b4a32cd6e1ULL},
        {7, 17, 1, 1, 0xe655e02e83baf0c2ULL},
        {1, 0, 0, 5, 0xd20bec61db555a34ULL},
        {42, 9, 3, 7, 0x03f602ccf0c71a93ULL},
    };
    for (auto& v : rng) expect_eq_u64("nodeRandom", streamAt(v.seed, v.node, v.domain, v.ctr), v.want);
    struct LV { u64 seed; int src, dst; u64 pkt; i64 delay; bool drop; };
    LV link[] = {
        {7, 0, 1, 1, 236232, false},
        {1, 2, 3, 5, 675547, true},
    };
    for (auto& v : link) {
        if (NetworkDelayNs(v.seed, v.src, v.dst, v.pkt) != v.delay) {
            std::printf("FAIL delay %llu %d %d %llu\n", (unsigned long long)v.seed, v.src, v.dst,
                        (unsigned long long)v.pkt);
            failures++;
        }
        if (NetworkDrop(v.seed, v.src, v.dst, v.pkt) != v.drop) {
            std::printf("FAIL drop %llu %d %d %llu\n", (unsigned long long)v.seed, v.src, v.dst,
                        (unsigned long long)v.pkt);
            failures++;
        }
    }
    std::printf("PASS TestLockstepVectors\n");
}

void test_step_deterministic() {
    Node a(Config{7, 1, 2, 100000000});
    Node b(Config{7, 1, 2, 100000000});
    for (int i = 0; i < 4; i++) {
        StepIn in;
        in.at = (i64)i * 1000000;
        in.kind = KindTimer;
        StepOut oa = a.Step(in);
        StepOut ob = b.Step(in);
        if (oa.timer_at != ob.timer_at || oa.wires.size() != ob.wires.size()) {
            std::printf("FAIL step %d differs\n", i);
            failures++;
            return;
        }
        for (size_t j = 0; j < oa.wires.size(); j++) {
            if (oa.wires[j].delay_ns != ob.wires[j].delay_ns || oa.wires[j].pkt != ob.wires[j].pkt ||
                oa.wires[j].dst != ob.wires[j].dst || oa.wires[j].msg.payload != ob.wires[j].msg.payload) {
                std::printf("FAIL wire %zu step %d differs\n", j, i);
                failures++;
                return;
            }
        }
    }
    if (a.trace.Text() != b.trace.Text()) {
        std::printf("FAIL same-seed traces differ\n");
        failures++;
        return;
    }
    std::printf("PASS TestLockstepStepDeterministic\n");
}

void test_node_vectors() {
    Node n(Config{7, 1, 2, 10000000});
    expect_eq_u64("initial state", n.state, 0xec779c3693f88501ULL);
    StepIn init;
    init.at = 0;
    init.kind = KindInit;
    n.Step(init);
    if (n.timer != 1111649) {
        std::printf("FAIL init timer=%lld\n", (long long)n.timer);
        failures++;
    }
    StepIn tstep;
    tstep.at = n.timer;
    tstep.kind = KindTimer;
    StepOut out = n.Step(tstep);
    expect_eq_u64("timer state", n.state, 0x85d3314bcb234402ULL);
    if (n.timer != 2138849 || n.reqSeq != 1 || n.pkt != 1) {
        std::printf("FAIL timer=%lld req=%llu pkt=%llu\n", (long long)n.timer,
                    (unsigned long long)n.reqSeq, (unsigned long long)n.pkt);
        failures++;
    }
    if (out.wires.size() != 1 || out.wires[0].dst != 0 || out.wires[0].pkt != 1 ||
        out.wires[0].delay_ns != 503836 || out.wires[0].msg.payload != 0x601276458f7d3bf5ULL) {
        std::printf("FAIL timer wire\n");
        failures++;
    }
    Node n0(Config{7, 0, 2, 10000000});
    Msg m = out.wires[0].msg;
    StepIn mstep;
    mstep.at = 1000000;
    mstep.kind = KindMsg;
    mstep.msg = m;
    mstep.has_msg = true;
    StepOut o0 = n0.Step(mstep);
    expect_eq_u64("msg state", n0.state, 0xf1b166cb189ffdd4ULL);
    if (n0.pkt != 1 || o0.wires.size() != 1 || o0.wires[0].dst != 1 || o0.wires[0].pkt != 1 ||
        o0.wires[0].delay_ns != 236232 || o0.wires[0].msg.payload != 0xc1aa4969c5b62cd6ULL) {
        std::printf("FAIL msg wire\n");
        failures++;
    }
    std::printf("PASS TestLockstepNodeVectors\n");
}

void test_sim() {
    auto [h1, e1] = run_sim(7, 2, 100000000);
    auto [h2, e2] = run_sim(7, 2, 100000000);
    for (size_t i = 0; i < h1.size(); i++) {
        if (h1[i] != h2[i] || e1[i] != e2[i]) {
            std::printf("FAIL same-seed node %zu differs\n", i);
            failures++;
        }
    }
    std::printf("PASS TestSameSeedSameTrace\n");
    auto [h7, _a] = run_sim(7, 2, 100000000);
    auto [h8, _b] = run_sim(8, 2, 100000000);
    for (size_t i = 0; i < h7.size(); i++) {
        if (h7[i] == h8[i]) {
            std::printf("FAIL node %zu hash did not change with seed\n", i);
            failures++;
        }
    }
    std::printf("PASS TestDifferentSeedDifferentTrace\n");
    for (int n : {4, 8}) {
        auto [a, _1] = run_sim(7, n, 100000000);
        auto [b, _2] = run_sim(7, n, 100000000);
        for (size_t i = 0; i < a.size(); i++) {
            if (a[i] != b[i]) {
                std::printf("FAIL N=%d node %zu hash differs\n", n, i);
                failures++;
            }
        }
    }
    std::printf("PASS TestScalingDeterministic\n");
    // pinned end-to-end hashes (sim N=2 seed=7 end 100 ms)
    auto [hp, _e] = run_sim(7, 2, 100000000);
    expect_eq_u64("sim N=2 seed=7 100ms node0", hp[0], 0xb2b18f948506aecfULL);
    expect_eq_u64("sim N=2 seed=7 100ms node1", hp[1], 0xc8bfd227930b75cdULL);
    std::printf("PASS TestSimPinnedHashes\n");
}

}  // namespace

int main() {
    test_vectors();
    test_step_deterministic();
    test_node_vectors();
    test_sim();
    if (failures) {
        std::printf("lockstep_test: %d FAILURES\n", failures);
        return 1;
    }
    std::printf("lockstep_test: ALL OK\n");
    return 0;
}

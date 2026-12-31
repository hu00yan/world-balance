/* demo_laneA.c — tiny in-process "lane A" simulator using detsim_trace.h.
 * usage: demo_laneA <trace-out> <seed> [steps] [seedfile]
 * Each step draws from the seed-derived RNG and logs the decision, the same way
 * a deterministic simulator would log its schedule/net decisions.
 * With a detsim-seed v1 file, the effect table (sched.pick / clock.jump /
 * effect.* events) is consumed from the same seed notation the tracer uses.
 */
#include "../src/detsim_trace.h"
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: demo_laneA <trace-out> <seed> [steps] [seedfile]\n"); return 2; }
    unsigned long long seed = strtoull(argv[2], NULL, 0);
    int steps = argc > 3 ? atoi(argv[3]) : 50;
    const char *seedfile = argc > 4 ? argv[4] : NULL;
    dt_trace *t = seedfile ? dt_open_seed(argv[1], seedfile) : dt_open(argv[1], seed);
    if (!t) { fprintf(stderr, "demo_laneA: cannot load seed file %s\n", seedfile); return 2; }

    unsigned long long log_len = 0;
    unsigned long long now_ms = 0;
    for (int i = 0; i < steps; i++) {
        unsigned long long r = dt_rand(t);
        int node = (int)(r % 3);
        int action = (int)((r >> 8) % 4);
        const dt_sev *sp = dt_seed_take(t, "sched.pick");
        if (sp) node = (sp->actor - 1) % 3;
        const dt_sev *cj = dt_seed_take(t, "clock.jump");
        if (cj) now_ms += (unsigned long long)cj->ms;
        if (action == 0) {
            log_len++;
            dt_event(t, "sim.append", "node=%d len=%llu", node, log_len);
        } else if (action == 1) {
            unsigned long long r2 = dt_rand(t);
            dt_event(t, "sim.partition", "node=%d peer=%d", node, (int)(r2 % 3));
        } else if (action == 2) {
            dt_event(t, "sim.clock", "node=%d now_ms=%llu", node, (unsigned long long)(i + 1) * 10 + now_ms);
        } else {
            dt_event(t, "sim.deliver", "node=%d len=%llu", node, log_len);
        }
    }
    dt_event(t, "sim.final", "log_len=%llu", log_len);
    printf("RESULT checksum=%016llx events=%llu\n", t->hash, t->events);
    dt_close(t);
    return 0;
}

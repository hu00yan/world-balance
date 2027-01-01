/* kfault_core.h — per-tid kernel fault decision core (N-1/N-8).
 * Mirrors the per-tid sequence/window/count/pct rule in Fault.lean. */
#ifndef DETSIM_KFAULT_CORE_H
#define DETSIM_KFAULT_CORE_H
#include "fault_core.h"

typedef struct {
    uint64_t at, until, count, pct;
} kf_event;

typedef struct {
    uint64_t seq;
    uint64_t fired;
} kf_tid_state;

static inline int kf_fire(const kf_event *e, const kf_tid_state *st,
                          uint64_t seed) {
    if (!fc_window_active(st->seq, e->at, e->until)) return 0;
    if (!fc_count_allows(st->fired, e->count)) return 0;
    if (e->pct != 0 && !fc_pct_fires(e->pct, seed, st->seq)) return 0;
    return 1;
}

static inline void kf_step(kf_event *e, kf_tid_state *st, uint64_t seed,
                           int *out_fire) {
    int f = kf_fire(e, st, seed);
    if (f) st->fired++;
    st->seq++;
    if (out_fire) *out_fire = f;
}

#endif

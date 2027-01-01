/* vclock_core.h — pure virtual-clock arithmetic shared by the C twin
 * (harness/src/detsim_ptrace.c), the A4 TTL workload (kernel/a4/src/workload_ttl.c)
 * and the CBMC refinement proof (formal/cbmc/timer_refinement.cpp).
 * The Lean model is formal/Clock.lean (VOp.apply, dueStep, windowActive). */
#ifndef DETSIM_VCLOCK_CORE_H
#define DETSIM_VCLOCK_CORE_H
#include <stdint.h>

#define VC_NS_PER_MS 1000000ULL
#define VC_NS_PER_SEC 1000000000ULL

static inline uint64_t vc_advance_ms(uint64_t now, uint64_t ms) {
    return now + ms * VC_NS_PER_MS;
}

static inline uint64_t vc_dur_ns(uint64_t sec, uint64_t nsec) {
    return sec * VC_NS_PER_SEC + nsec;
}

static inline uint64_t vc_abs_deadline(uint64_t sec, uint64_t nsec) {
    return sec * VC_NS_PER_SEC + nsec;
}

static inline uint64_t vc_sleep_rel(uint64_t now, uint64_t sec, uint64_t nsec) {
    return now + vc_dur_ns(sec, nsec);
}

/* absolute sleep: advance to the deadline, never backwards */
static inline uint64_t vc_sleep_abs(uint64_t now, uint64_t deadline) {
    return deadline > now ? deadline : now;
}

static inline uint64_t vc_abs_delta(uint64_t now, uint64_t deadline) {
    return deadline > now ? deadline - now : 0;
}

/* active for atSeq <= seq < untilSeq (untilSeq 0 = open-ended) */
static inline int vc_window_active(uint64_t seq, uint64_t atSeq, uint64_t untilSeq) {
    return seq >= atSeq && (untilSeq == 0 || seq < untilSeq);
}

static inline int vc_ge(uint64_t asec, uint64_t ansec, uint64_t bsec, uint64_t bnsec) {
    return asec > bsec || (asec == bsec && ansec >= bnsec);
}

/* fixed-step timer: minimum number of steps to reach `due` from `now`. */
static inline uint64_t vc_due_step(uint64_t now, uint64_t step, uint64_t due) {
    if (due <= now || step == 0) return 0;
    return (due - now + step - 1) / step;
}

#endif

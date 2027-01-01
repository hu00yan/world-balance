/* timer_refinement.cpp — CBMC refinement proof of shared/vclock_core.h against
 * the Lean clock/timer model in formal/Clock.lean (VOp.apply, dueStep,
 * windowActive). Also covers the arithmetic used by the A4 TTL workload and
 * the net.delay advance in the C twin. */
#include <stdint.h>
#include <stddef.h>
#include "../../shared/vclock_core.h"

unsigned long nondet_ulong(void);

int main(void) {
    uint64_t now = (uint64_t)nondet_ulong();
    __CPROVER_assume(now < 1000000000000ULL);          /* < 1e12 */

    /* clock.jump / net.delay: exact ms -> ns and monotone */
    uint64_t ms = (uint64_t)nondet_ulong();
    __CPROVER_assume(ms <= 1000000ULL);
    uint64_t adv = vc_advance_ms(now, ms);
    __CPROVER_assert(adv == now + ms * 1000000ULL, "clock.jump advance exact");
    __CPROVER_assert(adv >= now, "clock.jump monotone");
    __CPROVER_assert(vc_advance_ms(now, 5) == now + 5000000ULL, "net.delay advance exact");

    /* relative sleep-skip */
    uint64_t sec = (uint64_t)nondet_ulong();
    uint64_t nsec = (uint64_t)nondet_ulong();
    __CPROVER_assume(sec <= 100000ULL);
    __CPROVER_assume(nsec < 1000000000ULL);
    uint64_t rel = vc_sleep_rel(now, sec, nsec);
    __CPROVER_assert(rel == now + sec * 1000000000ULL + nsec,
                     "nanosleep relative advances exactly");
    __CPROVER_assert(rel >= now, "nanosleep relative monotone");

    /* absolute sleep-skip: never backwards, reaches the deadline */
    uint64_t dl = vc_abs_deadline(sec, nsec);
    uint64_t absv = vc_sleep_abs(now, dl);
    __CPROVER_assert(absv >= dl, "clock_nanosleep absolute reaches deadline");
    __CPROVER_assert(absv >= now, "clock_nanosleep absolute monotone");
    __CPROVER_assert(vc_abs_delta(now, dl) == absv - now,
                     "absolute delta equals resulting clock difference");

    /* until windows: half-open [atSeq, untilSeq), zero means open-ended */
    uint64_t seq = (uint64_t)nondet_ulong();
    uint64_t atSeq = (uint64_t)nondet_ulong();
    uint64_t untilSeq = (uint64_t)nondet_ulong();
    __CPROVER_assume(seq < 1000 && atSeq < 1000 && untilSeq < 1000);
    __CPROVER_assert(vc_window_active(seq, atSeq, untilSeq) ==
                     (seq >= atSeq && (untilSeq == 0 || seq < untilSeq)),
                     "until window is half-open");

    /* fixed-step timer: reach and minimality */
    uint64_t step = (uint64_t)nondet_ulong();
    uint64_t due = (uint64_t)nondet_ulong();
    __CPROVER_assume(step >= 1 && step <= 1000000000ULL);
    __CPROVER_assume(now <= due && due - now <= 1000000000000ULL);
    uint64_t k = vc_due_step(now, step, due);
    __CPROVER_assert(now + k * step >= due, "timer fires within dueStep steps");
    __CPROVER_assert(k > 0, "timer steps positive");
    __CPROVER_assert(now + (k - 1) * step < due, "timer fires at the first step");

    /* the TTL workload's 60 s window: 600 x 100 ms sleeps */
    uint64_t t0 = 1700000000000000000ULL;
    uint64_t ttl_due = t0 + 60ULL * 1000000000ULL;
    uint64_t ttl_k = vc_due_step(t0, 100000000ULL, ttl_due);
    __CPROVER_assert(ttl_k == 600, "TTL 60s has 600 100ms steps");
    __CPROVER_assert(t0 + ttl_k * 100000000ULL >= ttl_due,
                     "TTL deadline reached in 600 steps");

    /* workload_ttl ge() ordering helper */
    __CPROVER_assert(vc_ge(5, 10, 5, 10), "ge reflexive");
    __CPROVER_assert(vc_ge(6, 0, 5, 999999999), "ge by seconds");
    __CPROVER_assert(!vc_ge(5, 9, 5, 10), "ge by nanoseconds");
    return 0;
}

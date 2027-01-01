/* timer_refinement.cpp — CBMC refinement checks of shared/vclock_core.h against
 * formal/Clock.lean (VOp.apply, dueStep, windowActive), including the A4 TTL
 * arithmetic and the net.delay clock advance used by the C twin. */
#include <stdint.h>
#include <stddef.h>
#include "../../shared/vclock_core.h"

int main(void) {
    const uint64_t now = 1700000000000000000ULL;

    /* clock.jump / net.delay: exact ms -> ns and monotone */
    uint64_t adv = vc_advance_ms(now, 5000);
    __CPROVER_assert(adv == now + 5000ULL * 1000000ULL, "clock.jump advance exact");
    __CPROVER_assert(adv >= now, "clock.jump monotone");
    __CPROVER_assert(vc_advance_ms(now, 5) == now + 5000000ULL, "net.delay advance exact");

    /* relative sleep-skip */
    uint64_t rel = vc_sleep_rel(now, 1, 250000000ULL);
    __CPROVER_assert(rel == now + 1250000000ULL, "nanosleep relative advances exactly");
    __CPROVER_assert(rel >= now, "nanosleep relative monotone");

    /* absolute sleep-skip: never backwards, reaches the deadline */
    uint64_t dl = now + vc_abs_deadline(1, 500000000ULL);
    uint64_t absv = vc_sleep_abs(now, dl);
    __CPROVER_assert(absv == dl, "clock_nanosleep absolute reaches deadline");
    __CPROVER_assert(vc_sleep_abs(now, now - 1) == now, "clock_nanosleep absolute monotone");
    __CPROVER_assert(vc_abs_delta(now, dl) == dl - now,
                     "absolute delta equals resulting clock difference");

    /* until windows: half-open [atSeq, untilSeq), zero means open-ended */
    __CPROVER_assert(vc_window_active(3, 3, 0) == 1, "window at=seq open");
    __CPROVER_assert(vc_window_active(2, 3, 10) == 0, "window before at");
    __CPROVER_assert(vc_window_active(10, 3, 10) == 0, "window at until excluded");

    /* fixed-step timer: reach and minimality over the TTL window */
    uint64_t t0 = 1700000000000000000ULL;
    uint64_t ttl_due = t0 + 60ULL * 1000000000ULL;
    uint64_t ttl_k = vc_due_step(t0, 100000000ULL, ttl_due);
    __CPROVER_assert(ttl_k == 600, "TTL 60s has 600 100ms steps");
    __CPROVER_assert(t0 + ttl_k * 100000000ULL >= ttl_due,
                     "timer fires within dueStep steps");
    __CPROVER_assert(t0 + (ttl_k - 1) * 100000000ULL < ttl_due,
                     "timer fires at the first step");

    /* workload_ttl ge() ordering helper */
    __CPROVER_assert(vc_ge(5, 10, 5, 10), "ge reflexive");
    __CPROVER_assert(vc_ge(6, 0, 5, 999999999), "ge by seconds");
    __CPROVER_assert(!vc_ge(5, 9, 5, 10), "ge by nanoseconds");
    return 0;
}

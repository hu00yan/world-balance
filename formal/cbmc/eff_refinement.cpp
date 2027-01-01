/* eff_refinement.cpp — CBMC refinement of shared/eff_core.h (the pure decision
 * logic of kernel/a4/src/detsim_eff.c's BPF effect layer) against the Lean
 * model formal/Clock.lean:
 *   - mask bit combinations choose the same hook set as detsim_eff.c;
 *   - clock_gettime/gettimeofday/time values equal vclock/vtime;
 *   - relative sleep advances by VOp.sleepRel (exact-ms domain) and by
 *     ceil(nsec/1e6) ticks in general;
 *   - absolute sleep is VOp.sleepAbs (max(now, deadline), never backwards);
 *   - mask bit 16 skips without advancing the virtual clock.
 */
#include <stdint.h>
#include <stddef.h>
#include "../../shared/eff_core.h"

int main(void) {
    /* ---- mask bit combinations (which hooks attach / advance) ---- */
    __CPROVER_assert(eff_mask_clock(EFF_MASK_CLOCK) && !eff_mask_clock(EFF_MASK_RNG),
                     "mask 1: clock hook");
    __CPROVER_assert(eff_mask_rng(EFF_MASK_RNG) && !eff_mask_rng(EFF_MASK_CLOCK),
                     "mask 2: rng hook");
    __CPROVER_assert(eff_mask_time(EFF_MASK_TIME) && !eff_mask_time(EFF_MASK_SLEEP),
                     "mask 4: time hook");
    __CPROVER_assert(eff_attach_sleep(EFF_MASK_SLEEP) && eff_attach_sleep(EFF_MASK_SKIP) &&
                     !eff_attach_sleep(0),
                     "mask 8|16: sleep kprobes attach");
    __CPROVER_assert(eff_sleep_advances(EFF_MASK_SLEEP) && !eff_sleep_advances(EFF_MASK_SKIP) &&
                     eff_sleep_advances(EFF_MASK_SLEEP | EFF_MASK_SKIP),
                     "mask 8 wins over 16 for advance");
    __CPROVER_assert(eff_need_tick_map(EFF_MASK_CLOCK | EFF_MASK_SLEEP) &&
                     eff_need_tick_map(EFF_MASK_SKIP) &&
                     !eff_need_tick_map(EFF_MASK_RNG | EFF_MASK_TIME),
                     "mask: tick map needed for clock/sleep/skip");
    __CPROVER_assert(eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_CLOCK_GETTIME) &&
                     eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_GETTIMEOFDAY) &&
                     !eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_GETRANDOM),
                     "dispatch: clock rewrite matches nr 228/96 only");
    __CPROVER_assert(eff_rand_syscall(EFF_MASK_RNG, EFF_SYS_GETRANDOM) &&
                     !eff_rand_syscall(EFF_MASK_CLOCK, EFF_SYS_GETRANDOM),
                     "dispatch: getrandom nr 318 needs mask bit 2");
    __CPROVER_assert(eff_time_hook(EFF_MASK_TIME) && !eff_time_hook(EFF_MASK_CLOCK),
                     "dispatch: time fmod_ret needs mask bit 4");

    /* ---- clock_gettime == VOp.tick on nanoseconds since the epoch ---- */
    uint64_t n;
    __CPROVER_assume(n < 1000000000000ULL);
    uint64_t sec, nsec;
    eff_clock_gettime(n, &sec, &nsec);
    __CPROVER_assert(sec == EFF_EPOCH + n / 1000ULL, "clock_gettime sec formula");
    __CPROVER_assert(nsec < 1000000000ULL, "clock_gettime valid timespec");
    __CPROVER_assert(sec * 1000000000ULL + nsec == EFF_EPOCH_NS + n * 1000000ULL,
                     "clock_gettime == (VOp.tick n).apply epochNs");
    uint64_t gsec, gusec;
    eff_gettimeofday(n, &gsec, &gusec);
    __CPROVER_assert(gsec == sec && gusec == nsec / 1000ULL && gusec < 1000000ULL,
                     "gettimeofday shares the clock as (sec, usec)");

    /* ---- time() value == vtime seed n ---- */
    uint64_t seed;
    __CPROVER_assume(seed < 1000000ULL);
    __CPROVER_assert(eff_time_value(seed, n) ==
                     EFF_EPOCH + (seed % 1000ULL) * 1000ULL + n,
                     "time hook == vtime (epoch + (seed%1000)*1000 + n)");

    /* ---- relative sleep ---- */
    uint64_t now, ssec, snsec;
    __CPROVER_assume(now < 1000000000000ULL);
    __CPROVER_assume(ssec < 1000000ULL);
    __CPROVER_assume(snsec < 1000000000ULL);
    uint64_t rel = eff_sleep_next(now, 0, 1, ssec, snsec);
    __CPROVER_assert(rel >= now, "relative sleep never moves backwards");
    __CPROVER_assert(rel == now + ssec * 1000ULL + (snsec + 999999ULL) / 1000000ULL,
                     "relative delta = sec*1000 + ceil(nsec/1e6)");
    uint64_t d = eff_sleep_delta(0, snsec);
    __CPROVER_assert(d * 1000000ULL >= snsec &&
                     (d == 0 || (d - 1) * 1000000ULL < snsec),
                     "ceil(nsec/1e6) is the least number of ticks reaching ns");

    uint64_t k;
    __CPROVER_assume(k < 1000ULL);
    uint64_t relms = eff_sleep_next(now, 0, 1, ssec, k * 1000000ULL);
    __CPROVER_assert(relms * 1000000ULL ==
                     now * 1000000ULL + ssec * 1000000000ULL + k * 1000000ULL,
                     "relative sleep == VOp.sleepRel for exact-ms inputs");

    /* ---- absolute sleep == VOp.sleepAbs ---- */
    uint64_t asec;
    __CPROVER_assume(asec >= EFF_EPOCH && asec < EFF_EPOCH + 1000000ULL);
    uint64_t absms = eff_sleep_next(now, 1, 1, asec, k * 1000000ULL);
    __CPROVER_assert(absms >= now, "absolute sleep never backwards");
    __CPROVER_assert(EFF_EPOCH_NS + absms * 1000000ULL >=
                     asec * 1000000000ULL + k * 1000000ULL,
                     "absolute sleep reaches the deadline");
    {
        uint64_t nowNs = EFF_EPOCH_NS + now * 1000000ULL;
        uint64_t dlNs = asec * 1000000000ULL + k * 1000000ULL;
        uint64_t wantNs = dlNs > nowNs ? dlNs : nowNs;
        __CPROVER_assert(EFF_EPOCH_NS + absms * 1000000ULL == wantNs,
                         "absolute sleep == VOp.sleepAbs (exact-ms domain)");
    }

    /* ---- mask bit 16: skip without advancing ---- */
    __CPROVER_assert(eff_sleep_next(now, 0, 0, ssec, snsec) == now &&
                     eff_sleep_next(now, 1, 0, asec, snsec) == now,
                     "mask 16 skip without advance leaves the clock unchanged");
    return 0;
}

/* eff_selftest.c — local FTLC-runnable checks for shared/eff_core.h.
 * Complements eff_refinement.cpp (CBMC assertions) when CBMC is unavailable:
 * every assertion here is a concrete instance of the refinement obligations. */
#include <stdio.h>
#include <stdint.h>
#include "../../shared/eff_core.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(void) {
    CHECK(eff_mask_clock(EFF_MASK_CLOCK) && !eff_mask_clock(EFF_MASK_RNG));
    CHECK(eff_mask_rng(EFF_MASK_RNG) && !eff_mask_rng(EFF_MASK_CLOCK));
    CHECK(eff_mask_time(EFF_MASK_TIME) && !eff_mask_time(EFF_MASK_SLEEP));
    CHECK(eff_attach_sleep(EFF_MASK_SLEEP) && eff_attach_sleep(EFF_MASK_SKIP) && !eff_attach_sleep(0));
    CHECK(eff_sleep_advances(EFF_MASK_SLEEP) && !eff_sleep_advances(EFF_MASK_SKIP) &&
          eff_sleep_advances(EFF_MASK_SLEEP | EFF_MASK_SKIP));
    CHECK(eff_need_tick_map(EFF_MASK_CLOCK | EFF_MASK_SLEEP) && eff_need_tick_map(EFF_MASK_SKIP) &&
          !eff_need_tick_map(EFF_MASK_RNG | EFF_MASK_TIME));
    CHECK(eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_CLOCK_GETTIME) &&
          eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_GETTIMEOFDAY) &&
          !eff_clock_syscall(EFF_MASK_CLOCK, EFF_SYS_GETRANDOM));
    CHECK(eff_rand_syscall(EFF_MASK_RNG, EFF_SYS_GETRANDOM) &&
          !eff_rand_syscall(EFF_MASK_CLOCK, EFF_SYS_GETRANDOM));
    CHECK(eff_time_hook(EFF_MASK_TIME) && !eff_time_hook(EFF_MASK_CLOCK));

    uint64_t n = 123456789ULL;
    uint64_t sec, nsec, gsec, gusec;
    eff_clock_gettime(n, &sec, &nsec);
    CHECK(sec == EFF_EPOCH + n / 1000ULL);
    CHECK(nsec < 1000000000ULL);
    CHECK(sec * 1000000000ULL + nsec == EFF_EPOCH_NS + n * 1000000ULL);
    eff_gettimeofday(n, &gsec, &gusec);
    CHECK(gsec == sec && gusec == nsec / 1000ULL && gusec < 1000000ULL);
    CHECK(eff_time_value(7, n) == EFF_EPOCH + 7000ULL + n);

    uint64_t now = 5000ULL;
    CHECK(eff_sleep_next(now, 0, 1, 0, 1000000ULL) == now + 1ULL);
    CHECK(eff_sleep_next(now, 0, 1, 0, 1000001ULL) == now + 2ULL);
    CHECK(eff_sleep_next(now, 0, 1, 2, 500000ULL) == now + 2001ULL);
    CHECK(eff_sleep_next(now, 1, 1, EFF_EPOCH + 3, 250000000ULL) == now);
    CHECK(eff_sleep_next(now, 1, 1, EFF_EPOCH + 30, 0) == 30000ULL);
    CHECK(eff_sleep_next(now, 0, 0, 99, 999999999ULL) == now);
    CHECK(eff_sleep_next(now, 1, 0, EFF_EPOCH + 99, 0) == now);

    uint64_t k = 1234ULL;
    CHECK(eff_sleep_next(now, 0, 1, 3, k * 1000000ULL) * 1000000ULL ==
          now * 1000000ULL + 3ULL * 1000000000ULL + k * 1000000ULL);
    CHECK(eff_sleep_next(now, 1, 1, EFF_EPOCH + 30, k * 1000000ULL) == 30000ULL + k);
    puts("eff_selftest: all checks passed (shared/eff_core.h)");
    return 0;
}

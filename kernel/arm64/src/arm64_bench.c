/* arm64 speed microbench (FTLC): measures hooked syscalls using CNTVCT_EL0
 * (EL0 counter) so the deterministic virtual clock cannot self-time. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <time.h>

static inline uint64_t cntvct(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}
static inline uint64_t cntfrq(void) {
    uint64_t v;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    return v;
}

int main(void) {
    const long N = 200000;
    uint64_t f = cntfrq();
    double ns_per_tick = 1e9 / (double)f;
    uint64_t t0, t1;

    /* clock_gettime syscall */
    struct timespec ts;
    t0 = cntvct();
    for (long i = 0; i < N; i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    t1 = cntvct();
    double cgt_ns = (double)(t1 - t0) * ns_per_tick / (double)N;

    /* gettimeofday syscall */
    struct timeval tv;
    t0 = cntvct();
    for (long i = 0; i < N; i++) syscall(SYS_gettimeofday, &tv, (void *)0);
    t1 = cntvct();
    double gtod_ns = (double)(t1 - t0) * ns_per_tick / (double)N;

    /* getrandom(8) syscall */
    unsigned long long r;
    t0 = cntvct();
    for (long i = 0; i < N; i++) syscall(SYS_getrandom, &r, 8, 0);
    t1 = cntvct();
    double rnd_ns = (double)(t1 - t0) * ns_per_tick / (double)N;

    /* combined op: clock + gtod + getrandom (3 hooked syscalls) */
    t0 = cntvct();
    for (long i = 0; i < N; i++) {
        syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
        syscall(SYS_gettimeofday, &tv, (void *)0);
        syscall(SYS_getrandom, &r, 8, 0);
    }
    t1 = cntvct();
    double comb_ns = (double)(t1 - t0) * ns_per_tick / (double)N;

    printf("BENCH freq_mhz=%.1f clock_gettime=%.1fns gettimeofday=%.1fns getrandom8=%.1fns combined=%.1fns\n",
           (double)f / 1e6, cgt_ns, gtod_ns, rnd_ns, comb_ns);
    return 0;
}

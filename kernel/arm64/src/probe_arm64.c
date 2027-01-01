/* arm64 all-surface probe (N-14): time/RNG/sleep surfaces under the
 * deterministic kernel route. Prints PASS/FAIL per surface and a digest. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include <sys/times.h>
#include <sys/random.h>
#include <sys/syscall.h>

static int fails;
static uint64_t h = 1469598103934665603ULL;
static void mix(const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; }
}
static int ge(const struct timespec *a, const struct timespec *b) {
    return a->tv_sec > b->tv_sec || (a->tv_sec == b->tv_sec && a->tv_nsec >= b->tv_nsec);
}
static void check(const char *name, int ok, const char *detail) {
    if (!ok) fails++;
    printf("PROBE %-24s %s %s\n", name, ok ? "PASS" : "FAIL", detail ? detail : "");
}

int main(void) {
    struct timespec t[4];
    const clockid_t clk[4] = { CLOCK_MONOTONIC, CLOCK_REALTIME, CLOCK_BOOTTIME, CLOCK_MONOTONIC_RAW };
    const char *clkn[4] = { "clock_gettime_MONO", "clock_gettime_RT", "clock_gettime_BOOTTIME", "clock_gettime_MONO_RAW" };
    for (int i = 0; i < 4; i++) {
        int r = clock_gettime(clk[i], &t[i]);
        char d[96]; snprintf(d, sizeof d, "ret=%d sec=%lld nsec=%lld", r, (long long)t[i].tv_sec, (long long)t[i].tv_nsec);
        check(clkn[i], r == 0 && t[i].tv_sec >= 1700000000LL, d);
        mix(&t[i].tv_sec, sizeof t[i].tv_sec); mix(&t[i].tv_nsec, sizeof t[i].tv_nsec);
    }
    struct timeval tv;
    int rg = gettimeofday(&tv, (void *)0);
    char d[96]; snprintf(d, sizeof d, "ret=%d sec=%lld usec=%ld", rg, (long long)tv.tv_sec, (long)tv.tv_usec);
    check("gettimeofday", rg == 0 && tv.tv_sec >= 1700000000LL, d);
    mix(&tv.tv_sec, sizeof tv.tv_sec); mix(&tv.tv_usec, sizeof tv.tv_usec);

    struct tms tms;
    long tr = syscall(SYS_times, &tms);
    snprintf(d, sizeof d, "ret=%ld", tr);
    check("times_syscall", tr > 0, d);
    mix(&tr, sizeof tr);

    const int lens[6] = {1, 7, 8, 15, 16, 33};
    int rng_ok = 1;
    for (int i = 0; i < 6; i++) {
        unsigned char buf[64];
        memset(buf, 0xaa, sizeof buf);
        long r = syscall(SYS_getrandom, buf, lens[i], 0);
        if (r != lens[i]) rng_ok = 0;
        mix(buf, (size_t)lens[i]);
    }
    check("getrandom_lengths", rng_ok, "lens=1,7,8,15,16,33");
    unsigned char eb[16];
    int er = getentropy(eb, sizeof eb);
    check("getentropy_16", er == 0, "ret=0");
    mix(eb, sizeof eb);

    /* relative nanosleep(250ms) advances clock >= 250ms */
    struct timespec a, b, req = { 0, 250000000L };
    clock_gettime(CLOCK_MONOTONIC, &a);
    long rs = syscall(SYS_nanosleep, &req, (void *)0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    struct timespec exp = a; exp.tv_nsec += 250000000L;
    if (exp.tv_nsec >= 1000000000L) { exp.tv_nsec -= 1000000000L; exp.tv_sec++; }
    snprintf(d, sizeof d, "ret=%ld before=%lld.%09lld after=%lld.%09lld", rs, (long long)a.tv_sec, (long long)a.tv_nsec, (long long)b.tv_sec, (long long)b.tv_nsec);
    check("nanosleep_relative", rs == 0 && ge(&b, &exp), d);

    /* relative clock_nanosleep(100ms) */
    struct timespec req2 = { 0, 100000000L };
    clock_gettime(CLOCK_MONOTONIC, &a);
    long rc = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req2, (void *)0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    exp = a; exp.tv_nsec += 100000000L;
    if (exp.tv_nsec >= 1000000000L) { exp.tv_nsec -= 1000000000L; exp.tv_sec++; }
    snprintf(d, sizeof d, "ret=%ld", rc);
    check("clock_nanosleep_rel", rc == 0 && ge(&b, &exp), d);

    /* absolute clock_nanosleep(TIMER_ABSTIME) to now + 1.5s */
    clock_gettime(CLOCK_MONOTONIC, &a);
    struct timespec dl = a;
    dl.tv_sec += 1; dl.tv_nsec += 500000000L;
    if (dl.tv_nsec >= 1000000000L) { dl.tv_nsec -= 1000000000L; dl.tv_sec++; }
    long ra = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, TIMER_ABSTIME, &dl, (void *)0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    snprintf(d, sizeof d, "ret=%ld deadline=%lld.%09lld after=%lld.%09lld", ra, (long long)dl.tv_sec, (long long)dl.tv_nsec, (long long)b.tv_sec, (long long)b.tv_nsec);
    check("clock_nanosleep_abs", ra == 0 && ge(&b, &dl), d);

    printf("PROBE_SUMMARY fails=%d hash=%016llx\n", fails, (unsigned long long)h);
    return fails ? 1 : 0;
}

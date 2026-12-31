/* probe.c — differential API-semantics probe (FTLC-built).
 *
 * Runs a fixed sequence of the nondeterministic APIs that world-balance
 * substitutes — clock_gettime(CLOCK_MONOTONIC / CLOCK_REALTIME), time(),
 * getrandom/getentropy — plus a 4-thread runnable/liveness check, and prints
 * one JSON document describing the observable results.
 *
 * The same JSON schema is emitted by the virtual-component simulator
 * (formal/ContractSim.lean -> `contractsim`), so formal/diff/semantic_diff.py
 * can check both arms against the semantic contracts (value validity,
 * monotonicity, step, epoch, RNG lengths, scheduler liveness) and compare the
 * observable semantics.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/syscall.h>

#ifdef __APPLE__
#include <sys/random.h>
#endif

static const int RNG_LENS[] = {1, 7, 8, 15, 16, 33};
#define NRNG (int)(sizeof RNG_LENS / sizeof RNG_LENS[0])

static void print_ts(const char *id, const struct timespec *ts) {
    printf("{\"id\":\"%s\",\"sec\":%lld,\"nsec\":%ld}", id, (long long)ts->tv_sec, ts->tv_nsec);
}

static int fill_rnd(unsigned char *buf, size_t len) {
#ifdef __APPLE__
    return getentropy(buf, len) == 0 ? (int)len : -1;
#else
    return (int)syscall(SYS_getrandom, buf, len, 0);
#endif
}

#define NTH 4
static pthread_barrier_t barrier;
static int ran[NTH];

static void *worker(void *arg) {
    int id = (int)(intptr_t)arg;
    pthread_barrier_wait(&barrier);
    __atomic_fetch_add(&ran[id - 1], 1, __ATOMIC_SEQ_CST);
    return NULL;
}

int main(void) {
    struct timespec ts;
    int i;

    printf("{\n\"arm\":\"real\",\n\"clock\":[");
    for (i = 0; i < 6; i++) {
        if (i) printf(",");
        clock_gettime(CLOCK_MONOTONIC, &ts);
        print_ts("monotonic", &ts);
        printf(",");
        clock_gettime(CLOCK_REALTIME, &ts);
        print_ts("realtime", &ts);
        /* small delay so successive readings can advance */
        for (volatile int k = 0; k < 200000; k++) {}
    }
    printf("],\n\"time\":[");
    for (i = 0; i < 3; i++) {
        time_t t = time(NULL);
        if (i) printf(",");
        printf("%lld", (long long)t);
    }
    printf("],\n\"rng\":[");
    for (i = 0; i < NRNG; i++) {
        unsigned char buf[64];
        memset(buf, 0, sizeof buf);
        int got = fill_rnd(buf, (size_t)RNG_LENS[i]);
        if (i) printf(",");
        printf("{\"len\":%d,\"got\":%d,\"hex\":\"", RNG_LENS[i], got);
        if (got > 0)
            for (int j = 0; j < got && j < 64; j++) printf("%02x", buf[j]);
        printf("\"}");
    }
    printf("],\n\"sched\":{\"enqueue\":[1,2,3,4],\"ran\":[");

    pthread_t th[NTH];
    pthread_barrier_init(&barrier, NULL, NTH);
    memset(ran, 0, sizeof ran);
    for (i = 0; i < NTH; i++) pthread_create(&th[i], NULL, worker, (void *)(intptr_t)(i + 1));
    for (i = 0; i < NTH; i++) pthread_join(th[i], NULL);
    pthread_barrier_destroy(&barrier);
    int n = 0;
    for (i = 0; i < NTH; i++) {
        if (ran[i]) { if (n) printf(","); printf("%d", i + 1); n++; }
    }
    printf("]}\n}\n");
    return 0;
}

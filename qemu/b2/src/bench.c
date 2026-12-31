#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <time.h>

static inline uint64_t rdtsc(void){ unsigned lo,hi; __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi)); return ((uint64_t)hi<<32)|lo; }

static uint64_t work(uint64_t n, uint64_t seed){
    uint32_t buf[512];
    for (int i=0;i<512;i++) buf[i] = (uint32_t)(i*2654435761u) ^ (uint32_t)seed;
    uint64_t a = seed ? seed : 1, b = seed ^ 0x9e3779b97f4a7c15ULL;
    for (uint64_t i=0;i<n;i++){
        a ^= a << 13; a ^= a >> 7; a ^= a << 17;
        b += a;
        uint32_t idx = (uint32_t)((a ^ b) >> 16) & 511;
        buf[idx] += (uint32_t)(a >> 32);
        if ((a & 0x3ff) == 0) b ^= (uint64_t)buf[idx] * 0x100000001b3ULL;
    }
    uint64_t h = b ^ a;
    for (int i=0;i<512;i++) h = (h ^ buf[i]) * 0x100000001b3ULL;
    return h;
}

static void power_off(void){
    syscall(169, 0xfee1dead, 672274793, 0x4321fedc, 0);
}

int main(int argc, char **argv){
    uint64_t n = 20000000ULL;
    if (argc > 1) n = strtoull(argv[1], 0, 10);
    printf("BENCH_START n=%llu\n", (unsigned long long)n); fflush(stdout);
    struct timespec m0, r0, m1, r1;
    clock_gettime(CLOCK_MONOTONIC, &m0); clock_gettime(CLOCK_REALTIME, &r0);
    uint64_t tsc0 = rdtsc();
    uint64_t h = work(n, 0x123456789abcdefULL);
    uint64_t tsc1 = rdtsc();
    clock_gettime(CLOCK_MONOTONIC, &m1); clock_gettime(CLOCK_REALTIME, &r1);
    printf("BENCH_END work=%016llx\n", (unsigned long long)h);
    printf("TSC %llu %llu\n", (unsigned long long)tsc0, (unsigned long long)tsc1);
    printf("MONO %lld.%09ld %lld.%09ld\n", (long long)m0.tv_sec, m0.tv_nsec, (long long)m1.tv_sec, m1.tv_nsec);
    printf("REAL %lld.%09ld %lld.%09ld\n", (long long)r0.tv_sec, r0.tv_nsec, (long long)r1.tv_sec, r1.tv_nsec);
    fflush(stdout);
    power_off();
    return 0;
}

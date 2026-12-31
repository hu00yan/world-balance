#include <stdio.h>
#include <time.h>
#include <sys/syscall.h>
#include <unistd.h>

static unsigned long long rdtsc(void) {
    unsigned lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}

int main(void) {
    struct timespec ts, t2;
    for (int i = 0; i < 4; i++) {
        clock_gettime(CLOCK_REALTIME, &ts);
        syscall(SYS_clock_gettime, CLOCK_REALTIME, &t2);
        printf("vDSO  %lld.%09ld\n", (long long)ts.tv_sec, ts.tv_nsec);
        printf("SYS   %lld.%09ld\n", (long long)t2.tv_sec, t2.tv_nsec);
    }
    int N = 200000;
    unsigned long long s = rdtsc();
    for (int i = 0; i < N; i++) syscall(SYS_clock_gettime, CLOCK_REALTIME, &ts);
    unsigned long long e = rdtsc();
    printf("bench syscall_clock_gettime: %.1f cycles/op\n", (double)(e - s) / N);
    s = rdtsc();
    for (int i = 0; i < N; i++) clock_gettime(CLOCK_REALTIME, &ts);
    e = rdtsc();
    printf("bench vdso_clock_gettime:    %.1f cycles/op\n", (double)(e - s) / N);
    return 0;
}

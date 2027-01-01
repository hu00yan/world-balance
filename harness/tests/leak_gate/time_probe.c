#include <stdio.h>
#include <time.h>
#include <sys/time.h>
int main(void) {
    struct timespec a, b;
    struct timeval tv;
    clock_gettime(CLOCK_REALTIME, &a);
    clock_gettime(CLOCK_MONOTONIC, &b);
    gettimeofday(&tv, 0);
    printf("rt=%ld.%09ld mono=%ld.%09ld tv=%ld.%06ld t=%ld\n",
           (long)a.tv_sec, a.tv_nsec, (long)b.tv_sec, b.tv_nsec,
           (long)tv.tv_sec, (long)tv.tv_usec, (long)time(0));
    return 0;
}

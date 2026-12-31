#define _GNU_SOURCE
#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include <sys/syscall.h>
#include <unistd.h>
int main(void) {
    struct timeval tv; struct timespec ts;
    long r = syscall(SYS_gettimeofday, &tv, 0);
    printf("sys_gtod %ld %lld.%06ld\n", r, (long long)tv.tv_sec, (long)tv.tv_usec);
    gettimeofday(&tv, 0);
    printf("libc_gtod %lld.%06ld\n", (long long)tv.tv_sec, (long)tv.tv_usec);
    clock_gettime(CLOCK_REALTIME, &ts);
    printf("libc_cgt %lld.%09ld\n", (long long)ts.tv_sec, ts.tv_nsec);
    time_t t = time(0);
    printf("libc_time %lld\n", (long long)t);
    return 0;
}

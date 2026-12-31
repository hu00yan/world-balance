#define _GNU_SOURCE
#include <stdio.h>
#include <sys/time.h>
int main(void) {
    struct timeval tv;
    if (gettimeofday(&tv, (void *)0) != 0) return 1;
    printf("%lld.%06ld\n", (long long)tv.tv_sec, (long)tv.tv_usec);
    return 0;
}

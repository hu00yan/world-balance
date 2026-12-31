#define _GNU_SOURCE
#include <stdio.h>
#include <time.h>
int main(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 1;
    printf("%lld\n", (long long)ts.tv_sec);
    return 0;
}

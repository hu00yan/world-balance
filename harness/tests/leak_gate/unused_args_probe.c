#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include <sys/syscall.h>
int main(void) {
    struct timespec ts;
    long r = syscall(229 /* clock_getres */, 0xfff35666L, &ts);
    printf("clock_getres=%ld pid=%ld\n", r, (long)syscall(39));
    return 0;
}

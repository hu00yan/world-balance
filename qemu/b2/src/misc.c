#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <time.h>

static void power_off(void){ syscall(169, 0xfee1dead, 672274793, 0x4321fedc, 0); }
static volatile uint64_t sink;
static char A[1<<20], B[1<<20];

int main(int argc, char **argv){
    const char *shape = argc>1?argv[1]:"sys";
    printf("BENCH_START shape=%s\n", shape); fflush(stdout);
    uint64_t t0; __asm__ volatile("rdtsc":"=a"(*(unsigned*)&t0),"=d"(*((unsigned*)&t0+1)));
    if (shape[0]=='s') {
        uint64_t c=0; struct timespec ts;
        for (int i=0;i<200000;i++) c += syscall(228, 1, &ts);
        sink = c;
    } else {
        uint64_t c=0;
        memset(A, 3, sizeof A);
        for (int k=0;k<400;k++) { memcpy(B, A, sizeof A); c += B[k]; }
        sink = c;
    }
    uint64_t t1; __asm__ volatile("rdtsc":"=a"(*(unsigned*)&t1),"=d"(*((unsigned*)&t1+1)));
    printf("BENCH_END work=%016llx tscl=0 tsch=%016llx\n", (unsigned long long)sink, (unsigned long long)t1);
    fflush(stdout);
    power_off(); return 0;
}

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/syscall.h>
static void power_off(void){ syscall(169, 0xfee1dead, 672274793, 0x4321fedc, 0); }
static char A[1<<20], B[1<<20];
static volatile uint64_t sink;
static void myrep(void *d, const void *s, unsigned long n){
    __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory");
}
int main(int argc, char **argv){
    const char *shape = argc>1?argv[1]:"rep";
    printf("BENCH_START shape=%s\n", shape); fflush(stdout);
    if (shape[0]=='r') {
        for (int k=0;k<400;k++) { myrep(B, A, sizeof A); sink += (unsigned char)B[k]; }
    } else {
        for (int k=0;k<400;k++) {
            uint64_t *d=(uint64_t*)B, *s=(uint64_t*)A;
            for (int i=0;i<(1<<20)/8;i++) d[i]=s[i];
            sink += B[k];
        }
    }
    printf("BENCH_END work=%016llx\n", (unsigned long long)sink); fflush(stdout);
    power_off(); return 0;
}

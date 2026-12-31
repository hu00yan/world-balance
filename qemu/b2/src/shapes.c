#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/syscall.h>

static inline uint64_t rdtsc(void){ unsigned lo,hi; __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi)); return ((uint64_t)hi<<32)|lo; }

__attribute__((noinline)) static uint64_t tiny_loop(uint64_t n){
    uint64_t s = 1;
    for (uint64_t i=0;i<n;i++) { s += i * 3 + (s >> 1); }
    return s;
}
__attribute__((noinline)) static uint64_t wide_loop(uint64_t n){
    uint32_t b[16]; for (int i=0;i<16;i++) b[i]=i;
    uint64_t a = 0x9e3779b97f4a7c15ULL, c = 12345;
    for (uint64_t i=0;i<n;i++){
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
        a ^= a<<13; a ^= a>>7; a ^= a<<17; c += a; b[a&15] += (uint32_t)c;
    }
    uint64_t h=c;
    for (int i=0;i<16;i++) h=(h^b[i])*0x100000001b3ULL;
    return h;
}
static void power_off(void){ syscall(169, 0xfee1dead, 672274793, 0x4321fedc, 0); }

int main(int argc, char **argv){
    const char *shape = argc>1 ? argv[1] : "tiny";
    uint64_t n = argc>2 ? strtoull(argv[2],0,10) : 100000000ULL;
    printf("BENCH_START shape=%s n=%llu\n", shape, (unsigned long long)n); fflush(stdout);
    uint64_t t0 = rdtsc();
    uint64_t h = (shape[0]=='w') ? wide_loop(n) : tiny_loop(n);
    uint64_t t1 = rdtsc();
    printf("BENCH_END work=%016llx\n", (unsigned long long)h);
    printf("TSC %llu %llu\n", (unsigned long long)t0, (unsigned long long)t1);
    fflush(stdout);
    power_off(); return 0;
}

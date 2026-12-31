#include <stdio.h>
#include <stdint.h>
static uint64_t rdtsc(void){ unsigned lo,hi; __asm__ volatile("rdtsc":"=a"(lo),"=d"(hi)); return ((uint64_t)hi<<32)|lo; }
int main(void){
    volatile uint64_t s = 0;
    uint64_t t0 = rdtsc();
    for (uint64_t i = 0; i < 50000000ULL; i++) s += i * i;
    uint64_t t1 = rdtsc();
    printf("cpubench: %llu cycles (sum=%llu)\n", (unsigned long long)(t1 - t0), (unsigned long long)s);
    return 0;
}

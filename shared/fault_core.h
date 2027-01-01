/* fault_core.h — pure fault-event decisions shared by the tracer
 * (harness/src/detsim_ptrace.c) and the CBMC refinement proof
 * (formal/cbmc/fault_refinement.cpp).  Mirrors formal/Fault.lean. */
#ifndef DETSIM_FAULT_CORE_H
#define DETSIM_FAULT_CORE_H
#include <stdint.h>
#include <stddef.h>

static inline uint64_t fc_fnv1a(uint64_t h, const unsigned char *b, size_t n) {
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)b[i]; h *= 0x100000001b3ULL; }
    return h;
}

static inline uint64_t fc_roll(uint64_t seed, uint64_t seq) {
    unsigned char b[16];
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(seed >> (8 * i));
    for (int i = 0; i < 8; i++) b[8 + i] = (unsigned char)(seq >> (8 * i));
    return fc_fnv1a(0xcbf29ce484222325ULL, b, 16) % 100;
}

static inline int fc_window_active(uint64_t seq, uint64_t start, uint64_t stop) {
    return seq >= start && (stop == 0 || seq < stop);
}

static inline int fc_count_allows(uint64_t used, uint64_t count) {
    return count == 0 || used < count;
}

static inline int fc_pct_fires(uint64_t pct, uint64_t seed, uint64_t seq) {
    if (pct == 0) return 0;
    return fc_roll(seed, seq) < pct;
}
#endif

/* seed_core.h — pure canonicalisation + hash core for detsim-seed.
 *
 * Shared by the wb C++ CLI (src/wb/seed.cpp) and the in-process C twin
 * (harness/src/detsim_trace.h). The code-level refinement proof is
 * formal/cbmc/seed_core_refinement.cpp (CBMC, all inputs) with the Lean model
 * in formal/Seed.lean and the bridge definitions in formal/SeedCore.lean.
 */
#ifndef DETSIM_SEED_CORE_H
#define DETSIM_SEED_CORE_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define SEED_CORE_LINE 320
#define SEED_CORE_MAX_EVENTS 128

typedef struct {
    char op[40];
    long long at;
    long long ms;
    long long pct;
    long long errno_v;
    long long ops;
    long long count;
    long long actor;
    long long until;
    long long signal;
    char path[256];
    char value[64];
} seed_core_event;

static inline uint64_t seed_core_fnv(uint64_t h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) { h ^= (uint64_t)b[i]; h *= 0x100000001b3ULL; }
    return h;
}

/* canonical line; returns its length (< cap) or -1 if truncated / snprintf failed */
static inline int seed_core_canon_line(const seed_core_event *e, char *out, size_t cap) {
    int n;
    if (!strcmp(e->op, "clock.jump")) {
        n = snprintf(out, cap, "clock.jump at=%lld ms=%lld", e->at, e->ms);
        if (n >= 0 && e->until > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!strcmp(e->op, "disk.errno")) {
        n = snprintf(out, cap, "disk.errno at=%lld count=%lld errno=%lld ops=%lld",
                     e->at, e->count, e->errno_v, e->ops);
        if (n >= 0 && e->path[0] && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " path=%s", e->path);
        if (n >= 0 && e->pct > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " pct=%lld", e->pct);
        if (n >= 0 && e->until > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!strcmp(e->op, "net.loss")) {
        n = snprintf(out, cap, "net.loss at=%lld pct=%lld", e->at, e->pct);
        if (n >= 0 && e->until > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!strcmp(e->op, "net.delay")) {
        n = snprintf(out, cap, "net.delay at=%lld ms=%lld", e->at, e->ms);
        if (n >= 0 && e->until > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!strcmp(e->op, "sched.pick")) {
        n = snprintf(out, cap, "sched.pick actor=%lld at=%lld", e->actor, e->at);
    } else if (!strcmp(e->op, "proc.kill")) {
        n = snprintf(out, cap, "proc.kill at=%lld actor=%lld count=%lld signal=%lld",
                     e->at, e->actor, e->count, e->signal ? e->signal : 9);
    } else if (!strcmp(e->op, "proc.pause")) {
        n = snprintf(out, cap, "proc.pause at=%lld actor=%lld", e->at, e->actor);
        if (n >= 0 && e->until > 0 && (size_t)n < cap)
            n += snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else {
        n = snprintf(out, cap, "%s at=%lld value=%s", e->op, e->at, e->value);
    }
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

/* key order: (at, canonical line) — the same ordering as Python sorted() */
static inline int seed_core_cmp(long long at_a, const char *line_a,
                                long long at_b, const char *line_b) {
    if (at_a != at_b) return at_a < at_b ? -1 : 1;
    int c = strcmp(line_a, line_b);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
}

/* stable insertion sort producing the permutation `ord` of n lines */
static inline void seed_core_sort(const long long *ats, const char *const *lines,
                                  int n, int *ord) {
    for (int i = 0; i < n; i++) ord[i] = i;
    for (int i = 1; i < n; i++) {
        int k = ord[i], j = i - 1;
        while (j >= 0 && seed_core_cmp(ats[ord[j]], lines[ord[j]], ats[k], lines[k]) > 0) {
            ord[j + 1] = ord[j];
            j--;
        }
        ord[j + 1] = k;
    }
}

/* FNV-1a 64 of canonical text: "seed=<seed>\n" + sorted lines + "\n" each */
static inline uint64_t seed_core_hash(unsigned long long seed, int n,
                                      const char *const *sorted_lines,
                                      const size_t *line_lens) {
    uint64_t h = 0xcbf29ce484222325ULL;
    char hdr[48];
    int hl = snprintf(hdr, sizeof hdr, "seed=%llu\n", seed);
    h = seed_core_fnv(h, hdr, (size_t)hl);
    for (int i = 0; i < n; i++) {
        h = seed_core_fnv(h, sorted_lines[i], line_lens[i]);
        h = seed_core_fnv(h, "\n", 1);
    }
    return h;
}

#endif

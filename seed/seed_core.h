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

/* deterministic bounded writer: no libc formatting, so the CBMC proof sees
 * the same bytes as the C++ CLI and the C twin */
typedef struct { char *p; size_t cap; size_t n; } seed_core_out;

static inline void seed_core_ch(seed_core_out *o, char c) {
    if (o->n < o->cap) o->p[o->n] = c;
    o->n++;
}

static inline void seed_core_str(seed_core_out *o, const char *s) {
    while (*s) seed_core_ch(o, *s++);
}

static inline void seed_core_u64(seed_core_out *o, unsigned long long v) {
    char tmp[24];
    int k = 0;
    do { tmp[k++] = (char)('0' + (int)(v % 10ULL)); v /= 10ULL; } while (v != 0);
    while (k > 0) seed_core_ch(o, tmp[--k]);
}

static inline void seed_core_i64(seed_core_out *o, long long v) {
    unsigned long long m;
    if (v < 0) { seed_core_ch(o, '-'); m = (unsigned long long)(-(v + 1)) + 1ULL; }
    else m = (unsigned long long)v;
    seed_core_u64(o, m);
}

/* canonical line; returns its length (< cap) or -1 if truncated */
static inline int seed_core_canon_line(const seed_core_event *e, char *out, size_t cap) {
    seed_core_out o = {out, cap, 0};
    if (!strcmp(e->op, "clock.jump")) {
        seed_core_str(&o, "clock.jump at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " ms="); seed_core_i64(&o, e->ms);
        if (e->until > 0) { seed_core_str(&o, " until="); seed_core_i64(&o, e->until); }
    } else if (!strcmp(e->op, "disk.errno")) {
        seed_core_str(&o, "disk.errno at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " count="); seed_core_i64(&o, e->count);
        seed_core_str(&o, " errno="); seed_core_i64(&o, e->errno_v);
        seed_core_str(&o, " ops="); seed_core_i64(&o, e->ops);
        if (e->path[0]) { seed_core_str(&o, " path="); seed_core_str(&o, e->path); }
        if (e->pct > 0) { seed_core_str(&o, " pct="); seed_core_i64(&o, e->pct); }
        if (e->until > 0) { seed_core_str(&o, " until="); seed_core_i64(&o, e->until); }
    } else if (!strcmp(e->op, "net.loss")) {
        seed_core_str(&o, "net.loss at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " pct="); seed_core_i64(&o, e->pct);
        if (e->until > 0) { seed_core_str(&o, " until="); seed_core_i64(&o, e->until); }
    } else if (!strcmp(e->op, "net.delay")) {
        seed_core_str(&o, "net.delay at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " ms="); seed_core_i64(&o, e->ms);
        if (e->until > 0) { seed_core_str(&o, " until="); seed_core_i64(&o, e->until); }
    } else if (!strcmp(e->op, "sched.pick")) {
        seed_core_str(&o, "sched.pick actor="); seed_core_i64(&o, e->actor);
        seed_core_str(&o, " at="); seed_core_i64(&o, e->at);
    } else if (!strcmp(e->op, "proc.kill")) {
        seed_core_str(&o, "proc.kill at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " actor="); seed_core_i64(&o, e->actor);
        seed_core_str(&o, " count="); seed_core_i64(&o, e->count);
        seed_core_str(&o, " signal="); seed_core_i64(&o, e->signal ? e->signal : 9);
    } else if (!strcmp(e->op, "proc.pause")) {
        seed_core_str(&o, "proc.pause at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " actor="); seed_core_i64(&o, e->actor);
        if (e->until > 0) { seed_core_str(&o, " until="); seed_core_i64(&o, e->until); }
    } else {
        seed_core_str(&o, e->op); seed_core_str(&o, " at="); seed_core_i64(&o, e->at);
        seed_core_str(&o, " value="); seed_core_str(&o, e->value);
    }
    if (o.n >= cap) return -1;
    out[o.n] = '\0';
    return (int)o.n;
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
    seed_core_out o = {hdr, sizeof hdr, 0};
    seed_core_str(&o, "seed="); seed_core_u64(&o, seed); seed_core_ch(&o, '\n');
    h = seed_core_fnv(h, hdr, o.n);
    for (int i = 0; i < n; i++) {
        h = seed_core_fnv(h, sorted_lines[i], line_lens[i]);
        h = seed_core_fnv(h, "\n", 1);
    }
    return h;
}

#endif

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

/* ---- small bounded formatter (no libc snprintf: verifiable by CBMC) ---- */
typedef struct { char *out; size_t cap; size_t len; int fail; } seed_core_buf;

static inline void sc_putc(seed_core_buf *b, char c) {
    if (b->fail) return;
    if (b->len + 1 >= b->cap) { b->fail = 1; return; }
    b->out[b->len++] = c;
}
static inline void sc_puts(seed_core_buf *b, const char *s) {
    while (*s) sc_putc(b, *s++);
}
static inline void sc_putull(seed_core_buf *b, unsigned long long u) {
    char tmp[24];
    int n = 0;
    for (int i = 0; i < 20; i++) {
        tmp[n++] = (char)('0' + (char)(u % 10));
        u /= 10;
        if (u == 0) break;
    }
    for (int i = 0; i < 20; i++) {
        if (n == 0) break;
        sc_putc(b, tmp[--n]);
    }
}
static inline void sc_putll(seed_core_buf *b, long long v) {
    unsigned long long u;
    if (v < 0) { sc_putc(b, '-'); u = 0ULL - (unsigned long long)v; }
    else u = (unsigned long long)v;
    sc_putull(b, u);
}

/* canonical line; returns its length (< cap) or -1 if truncated */
static inline int seed_core_canon_line(const seed_core_event *e, char *out, size_t cap) {
    seed_core_buf b = {out, cap, 0, 0};
    if (!strcmp(e->op, "clock.jump")) {
        sc_puts(&b, "clock.jump at="); sc_putll(&b, e->at);
        sc_puts(&b, " ms="); sc_putll(&b, e->ms);
        if (e->until > 0) { sc_puts(&b, " until="); sc_putll(&b, e->until); }
    } else if (!strcmp(e->op, "disk.errno")) {
        sc_puts(&b, "disk.errno at="); sc_putll(&b, e->at);
        sc_puts(&b, " count="); sc_putll(&b, e->count);
        sc_puts(&b, " errno="); sc_putll(&b, e->errno_v);
        sc_puts(&b, " ops="); sc_putll(&b, e->ops);
        if (e->path[0]) { sc_puts(&b, " path="); sc_puts(&b, e->path); }
        if (e->pct > 0) { sc_puts(&b, " pct="); sc_putll(&b, e->pct); }
        if (e->until > 0) { sc_puts(&b, " until="); sc_putll(&b, e->until); }
    } else if (!strcmp(e->op, "net.loss")) {
        sc_puts(&b, "net.loss at="); sc_putll(&b, e->at);
        sc_puts(&b, " pct="); sc_putll(&b, e->pct);
        if (e->until > 0) { sc_puts(&b, " until="); sc_putll(&b, e->until); }
    } else if (!strcmp(e->op, "net.delay")) {
        sc_puts(&b, "net.delay at="); sc_putll(&b, e->at);
        sc_puts(&b, " ms="); sc_putll(&b, e->ms);
        if (e->until > 0) { sc_puts(&b, " until="); sc_putll(&b, e->until); }
    } else if (!strcmp(e->op, "sched.pick")) {
        sc_puts(&b, "sched.pick actor="); sc_putll(&b, e->actor);
        sc_puts(&b, " at="); sc_putll(&b, e->at);
    } else if (!strcmp(e->op, "proc.kill")) {
        sc_puts(&b, "proc.kill at="); sc_putll(&b, e->at);
        sc_puts(&b, " actor="); sc_putll(&b, e->actor);
        sc_puts(&b, " count="); sc_putll(&b, e->count);
        sc_puts(&b, " signal="); sc_putll(&b, e->signal ? e->signal : 9);
    } else if (!strcmp(e->op, "proc.pause")) {
        sc_puts(&b, "proc.pause at="); sc_putll(&b, e->at);
        sc_puts(&b, " actor="); sc_putll(&b, e->actor);
        if (e->until > 0) { sc_puts(&b, " until="); sc_putll(&b, e->until); }
    } else {
        sc_puts(&b, e->op);
        sc_puts(&b, " at="); sc_putll(&b, e->at);
        sc_puts(&b, " value="); sc_puts(&b, e->value);
    }
    if (b.fail || b.len >= cap) return -1;
    out[b.len] = 0;
    return (int)b.len;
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
    seed_core_buf b = {hdr, sizeof hdr, 0, 0};
    sc_puts(&b, "seed="); sc_putull(&b, seed); sc_putc(&b, '\n');
    if (b.fail) return h;
    h = seed_core_fnv(h, hdr, b.len);
    for (int i = 0; i < n; i++) {
        h = seed_core_fnv(h, sorted_lines[i], line_lens[i]);
        h = seed_core_fnv(h, "\n", 1);
    }
    return h;
}

#endif

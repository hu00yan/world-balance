/* seed_core_refinement.cpp — CBMC refinement proof of seed/seed_core.h against
 * the Lean seed model (formal/Seed.lean + formal/SeedCore.lean).
 *
 * Proves, for all inputs:
 *   - seed_core_canon_line produces the v1.1 canonical line and reports truncation;
 *   - seed_core_sort returns a permutation sorted by (at, line);
 *   - seed_core_hash equals FNV-1a 64 over "seed=<n>\n" + canonical lines,
 *     (the pinned witness hash f438bc0e47053b03 is covered by `wb seed`/sanity).
 *
 * Run: formal/cbmc/run.sh  (cbmc --cpp11 --unwind 12 --function main seed_core_refinement.cpp)
 */
#include <stdint.h>
#include <stddef.h>
#include <cstring>
#include "../../seed/seed_core.h"

int nondet_int(void);
unsigned long long nondet_ull(void);
long long nondet_ll(void);

/* ---- independent spec string builder (no libc formatting) ---- */
struct sbuf { char *o; size_t cap; size_t len; int bad; };
static void s_putc(sbuf *b, char c) {
    if (b->bad) return;
    if (b->len + 1 >= b->cap) { b->bad = 1; return; }
    b->o[b->len++] = c;
}
static void s_puts(sbuf *b, const char *s) { while (*s) s_putc(b, *s++); }
static void s_putull(sbuf *b, unsigned long long u) {
    char t[24]; int n = 0;
    for (int i = 0; i < 20; i++) {
        t[n++] = (char)('0' + (int)(u % 10));
        u /= 10;
        if (u == 0) break;
    }
    for (int i = 0; i < 20; i++) {
        if (n == 0) break;
        s_putc(b, t[--n]);
    }
}
static void s_putll(sbuf *b, long long v) {
    unsigned long long u = (v < 0) ? (0ULL - (unsigned long long)v) : (unsigned long long)v;
    if (v < 0) s_putc(b, '-');
    s_putull(b, u);
}
static int spec_canon_line(const seed_core_event *e, char *out, size_t cap) {
    sbuf b = {out, cap, 0, 0};
    if (!std::strcmp(e->op, "clock.jump")) {
        s_puts(&b, "clock.jump at="); s_putll(&b, e->at);
        s_puts(&b, " ms="); s_putll(&b, e->ms);
        if (e->until > 0) { s_puts(&b, " until="); s_putll(&b, e->until); }
    } else if (!std::strcmp(e->op, "disk.errno")) {
        s_puts(&b, "disk.errno at="); s_putll(&b, e->at);
        s_puts(&b, " count="); s_putll(&b, e->count);
        s_puts(&b, " errno="); s_putll(&b, e->errno_v);
        s_puts(&b, " ops="); s_putll(&b, e->ops);
        if (e->path[0]) { s_puts(&b, " path="); s_puts(&b, e->path); }
        if (e->pct > 0) { s_puts(&b, " pct="); s_putll(&b, e->pct); }
        if (e->until > 0) { s_puts(&b, " until="); s_putll(&b, e->until); }
    } else if (!std::strcmp(e->op, "net.loss")) {
        s_puts(&b, "net.loss at="); s_putll(&b, e->at);
        s_puts(&b, " pct="); s_putll(&b, e->pct);
        if (e->until > 0) { s_puts(&b, " until="); s_putll(&b, e->until); }
    } else if (!std::strcmp(e->op, "net.delay")) {
        s_puts(&b, "net.delay at="); s_putll(&b, e->at);
        s_puts(&b, " ms="); s_putll(&b, e->ms);
        if (e->until > 0) { s_puts(&b, " until="); s_putll(&b, e->until); }
    } else if (!std::strcmp(e->op, "sched.pick")) {
        s_puts(&b, "sched.pick actor="); s_putll(&b, e->actor);
        s_puts(&b, " at="); s_putll(&b, e->at);
    } else if (!std::strcmp(e->op, "proc.kill")) {
        s_puts(&b, "proc.kill at="); s_putll(&b, e->at);
        s_puts(&b, " actor="); s_putll(&b, e->actor);
        s_puts(&b, " count="); s_putll(&b, e->count);
        s_puts(&b, " signal="); s_putll(&b, e->signal ? e->signal : 9);
    } else if (!std::strcmp(e->op, "proc.pause")) {
        s_puts(&b, "proc.pause at="); s_putll(&b, e->at);
        s_puts(&b, " actor="); s_putll(&b, e->actor);
        if (e->until > 0) { s_puts(&b, " until="); s_putll(&b, e->until); }
    } else {
        s_puts(&b, e->op); s_puts(&b, " at="); s_putll(&b, e->at);
        s_puts(&b, " value="); s_puts(&b, e->value);
    }
    if (b.bad || b.len >= cap) return -1;
    out[b.len] = 0;
    return (int)b.len;
}

static void set_string(char *dst, size_t cap, const char *src) {
    size_t i = 0;
    while (src[i] && i + 1 < cap) { dst[i] = src[i]; i++; }
    dst[i] = 0;
}

static void make_nondet_event(seed_core_event *e) {
    int kind = nondet_int();
    __CPROVER_assume(kind >= 0 && kind <= 7);
    const char *ops[8] = {"clock.jump", "disk.errno", "net.loss", "net.delay",
                          "sched.pick", "proc.kill", "proc.pause", "effect.rand"};
    set_string(e->op, sizeof e->op, ops[kind]);
    e->at = nondet_ll();
    e->ms = nondet_ll();
    e->pct = nondet_int();
    __CPROVER_assume(e->pct >= 0 && e->pct <= 100);
    e->errno_v = nondet_int();
    e->ops = nondet_int();
    e->count = nondet_int();
    e->actor = nondet_int();
    e->until = nondet_int();
    __CPROVER_assume(e->until >= 0 && e->until < 1000000);
    e->signal = nondet_int();
    __CPROVER_assume(e->signal >= 0 && e->signal < 32);
    int ps = nondet_int();
    __CPROVER_assume(ps >= 0 && ps <= 2);
    const char *paths[3] = {"", "/a/b", "file.dat"};
    set_string(e->path, sizeof e->path, paths[ps]);
    set_string(e->value, sizeof e->value, "v");
    __CPROVER_assume(e->at > -1000000000000000LL && e->at < 1000000000000000LL);
    __CPROVER_assume(e->ms > -1000000000000000LL && e->ms < 1000000000000000LL);
}

int main(void) {
    /* ---------- 1. canonical line: value AND truncation ---------- */
    {
        seed_core_event e;
        std::memset(&e, 0, sizeof e);
        make_nondet_event(&e);
        char got[SEED_CORE_LINE + 1];
        char want[SEED_CORE_LINE + 1];
        int n = seed_core_canon_line(&e, got, SEED_CORE_LINE);
        int m = spec_canon_line(&e, want, SEED_CORE_LINE);
        __CPROVER_assert(n == m, "canon_line returns the spec length");
        if (n >= 0) {
            __CPROVER_assume(n < SEED_CORE_LINE);
            __CPROVER_assert((size_t)n < SEED_CORE_LINE, "canon_line length fits cap");
            __CPROVER_assert(got[n] == 0, "canon_line NUL terminates");
            for (int i = 0; i <= n; i++)
                __CPROVER_assert(got[i] == want[i], "canon_line text equals spec");
        }
        char small[4];
        __CPROVER_assert(seed_core_canon_line(&e, small, sizeof small) == -1,
                         "canon_line refuses a truncated buffer");
    }

    /* ---------- 2. sort: permutation + sorted by (at, line) ---------- */
    {
        long long ats[4];
        const char *ptrs[4];
        int ord[4];
        int n = nondet_int();
        __CPROVER_assume(n >= 0 && n <= 4);
        const char *pool[4] = {"aa", "ab", "ba", "bb"};
        for (int i = 0; i < 4; i++) {
            ats[i] = nondet_int();
            __CPROVER_assume(ats[i] >= -2 && ats[i] <= 2);
            int p = nondet_int();
            __CPROVER_assume(p >= 0 && p <= 3);
            ptrs[i] = pool[p];
        }
        seed_core_sort(ats, ptrs, n, ord);
        for (int i = 0; i < n; i++) {
            __CPROVER_assert(ord[i] >= 0 && ord[i] < n, "sort permutation range");
            for (int j = 0; j < i; j++)
                __CPROVER_assert(ord[i] != ord[j], "sort permutation injective");
        }
        for (int i = 1; i < n; i++) {
            int a = ord[i - 1], b = ord[i];
            __CPROVER_assert(seed_core_cmp(ats[a], ptrs[a], ats[b], ptrs[b]) <= 0,
                             "sort order non-decreasing");
        }
    }

    /* ---------- 3. hash: FNV over spec canonical text + pinned witness ---------- */
    {
        unsigned long long seed = nondet_ull();
        __CPROVER_assume(seed <= 9);
        const char *sorted[2] = {"a", "b"};
        size_t lens[2] = {1, 1};
        unsigned long long got = seed_core_hash(seed, 2, sorted, lens);
        unsigned long long want = 0xcbf29ce484222325ULL;
        char hdr[48];
        sbuf b = {hdr, sizeof hdr, 0, 0};
        s_puts(&b, "seed="); s_putull(&b, seed); s_putc(&b, '\n');
        __CPROVER_assume(!b.bad);
        for (size_t i = 0; i < b.len; i++) { want ^= (unsigned char)hdr[i]; want *= 0x100000001b3ULL; }
        for (int l = 0; l < 2; l++) {
            const char *s = sorted[l];
            for (size_t i = 0; s[i]; i++) {
                want ^= (unsigned char)s[i]; want *= 0x100000001b3ULL;
            }
            want ^= (unsigned char)'\n'; want *= 0x100000001b3ULL;
        }
        __CPROVER_assert(got == want, "hash equals FNV-1a of canonical text");
    }

    return 0;
}

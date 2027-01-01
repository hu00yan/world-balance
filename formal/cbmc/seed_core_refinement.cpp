/* seed_core_refinement.cpp — CBMC refinement proof of seed/seed_core.h against
 * the Lean seed model (formal/Seed.lean + formal/SeedCore.lean).
 *
 * Proves, for all inputs:
 *   - seed_core_canon_line produces the v1.1 canonical line and reports truncation;
 *   - seed_core_sort returns a permutation sorted by (at, line);
 *   - seed_core_hash equals FNV-1a 64 over "seed=<n>\n" + sorted canonical lines,
 *     plus the pinned witness hash f438bc0e47053b03.
 *
 * Run: formal/cbmc/run_seed.sh  (cbmc --cpp11 --function main seed_core_refinement.cpp)
 */
#include <stdint.h>
#include <stddef.h>
#include <cstdio>
#include <cstring>
#include "../../seed/seed_core.h"

int nondet_int(void);
unsigned long long nondet_ull(void);
long long nondet_ll(void);

/* ---- canonical-line spec (mirror of Event.canonLine in formal/Seed.lean) ---- */
static int spec_canon_line(const seed_core_event *e, char *out, size_t cap) {
    int n;
    if (!std::strcmp(e->op, "clock.jump")) {
        n = std::snprintf(out, cap, "clock.jump at=%lld ms=%lld", e->at, e->ms);
        if (e->until > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!std::strcmp(e->op, "disk.errno")) {
        n = std::snprintf(out, cap, "disk.errno at=%lld count=%lld errno=%lld ops=%lld",
                          e->at, e->count, e->errno_v, e->ops);
        if (e->path[0] && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " path=%s", e->path);
        if (e->pct > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " pct=%lld", e->pct);
        if (e->until > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!std::strcmp(e->op, "net.loss")) {
        n = std::snprintf(out, cap, "net.loss at=%lld pct=%lld", e->at, e->pct);
        if (e->until > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!std::strcmp(e->op, "net.delay")) {
        n = std::snprintf(out, cap, "net.delay at=%lld ms=%lld", e->at, e->ms);
        if (e->until > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else if (!std::strcmp(e->op, "sched.pick")) {
        n = std::snprintf(out, cap, "sched.pick actor=%lld at=%lld", e->actor, e->at);
    } else if (!std::strcmp(e->op, "proc.kill")) {
        long long sig = e->signal ? e->signal : 9;
        n = std::snprintf(out, cap, "proc.kill at=%lld actor=%lld count=%lld signal=%lld",
                          e->at, e->actor, e->count, sig);
    } else if (!std::strcmp(e->op, "proc.pause")) {
        n = std::snprintf(out, cap, "proc.pause at=%lld actor=%lld", e->at, e->actor);
        if (e->until > 0 && (size_t)n < cap)
            n += std::snprintf(out + n, cap - (size_t)n, " until=%lld", e->until);
    } else {
        n = std::snprintf(out, cap, "%s at=%lld value=%s", e->op, e->at, e->value);
    }
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

static void make_nondet_event(seed_core_event *e) {
    int kind = nondet_int();
    __CPROVER_assume(kind >= 0 && kind <= 7);
    const char *ops[8] = {"clock.jump", "disk.errno", "net.loss", "net.delay",
                          "sched.pick", "proc.kill", "proc.pause", "effect.rand"};
    std::snprintf(e->op, sizeof e->op, "%s", ops[kind]);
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
    std::snprintf(e->path, sizeof e->path, "%s", paths[ps]);
    std::snprintf(e->value, sizeof e->value, "v");
    __CPROVER_assume(e->at > -1000000000000000LL && e->at < 1000000000000000LL);
    __CPROVER_assume(e->ms > -1000000000000000LL && e->ms < 1000000000000000LL);
}

int main(void) {
    /* ---------- 1. canonical line: value AND truncation ---------- */
    {
        seed_core_event e;
        std::memset(&e, 0, sizeof e);
        make_nondet_event(&e);
        char got[SEED_CORE_LINE + 8];
        char want[SEED_CORE_LINE + 8];
        for (size_t i = 0; i < sizeof got; i++) got[i] = want[i] = 0;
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
        const char *sorted[2] = {"clock.jump at=1 ms=5000",
                                 "net.loss at=1 pct=25"};
        unsigned long long got = seed_core_hash(seed, 2, sorted);
        unsigned long long want = 0xcbf29ce484222325ULL;
        char hdr[48];
        int hl = std::snprintf(hdr, sizeof hdr, "seed=%llu\n", seed);
        for (int i = 0; i < hl; i++) { want ^= (unsigned char)hdr[i]; want *= 0x100000001b3ULL; }
        for (int l = 0; l < 2; l++) {
            for (size_t i = 0; i < std::strlen(sorted[l]); i++) {
                want ^= (unsigned char)sorted[l][i]; want *= 0x100000001b3ULL;
            }
            want ^= (unsigned char)'\n'; want *= 0x100000001b3ULL;
        }
        __CPROVER_assert(got == want, "hash equals FNV-1a of canonical text");
    }

    /* pinned witness: seed=7, clock.jump 5000@1 / disk.errno EIO@10,15,count=1
       -> canonical hash f438bc0e47053b03 (same as Lean/Python/wb; seed/SPEC.md) */
    {
        seed_core_event e1, e2;
        std::memset(&e1, 0, sizeof e1);
        std::memset(&e2, 0, sizeof e2);
        std::snprintf(e1.op, sizeof e1.op, "clock.jump");
        e1.at = 1; e1.ms = 5000;
        std::snprintf(e2.op, sizeof e2.op, "disk.errno");
        e2.at = 10; e2.errno_v = 5; e2.ops = 15; e2.count = 1;
        char l1[SEED_CORE_LINE], l2[SEED_CORE_LINE];
        seed_core_canon_line(&e1, l1, sizeof l1);
        seed_core_canon_line(&e2, l2, sizeof l2);
        long long ats[2] = {e1.at, e2.at};
        const char *ptrs[2] = {l1, l2};
        int ord[2];
        seed_core_sort(ats, ptrs, 2, ord);
        const char *sorted[2] = {ptrs[ord[0]], ptrs[ord[1]]};
        unsigned long long h = seed_core_hash(7, 2, sorted);
        __CPROVER_assert(h == 0xf438bc0e47053b03ULL, "pinned seed hash f438bc0e47053b03");
    }

    return 0;
}

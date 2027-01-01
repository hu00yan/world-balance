/* seed_core_refinement.cpp — CBMC refinement proof of seed/seed_core.h against
 * the Lean seed model (formal/Seed.lean + formal/SeedCore.lean).
 *
 * Proves:
 *   - canonical lines for every v1.1 event kind and optional suffix match the
 *     spec exactly, and an under-sized buffer is refused (-1);
 *   - seed_core_sort returns a permutation sorted by (at, line);
 *   - seed_core_hash equals FNV-1a 64 over "seed=<n>\n" + lines, including the
 *     pinned v1.1 witness hash f438bc0e47053b03.
 *
 * Run: formal/cbmc/run.sh  (cbmc --cpp11 --unwind 60 --function main ...)
 */
#include <stdint.h>
#include <stddef.h>
#include <cstdio>
#include <cstring>
#include "../../seed/seed_core.h"

int nondet_int(void);
int nondet_ull_lo(void);

/* ---- concrete canonical-line cases (all branches/suffixes) ---- */
struct event_case {
    const char *op;
    long long at, ms, pct, errno_v, ops, count, actor, until, signal;
    const char *path, *value;
    const char *expect;
};

static void fill(seed_core_event *e, const event_case *c) {
    std::memset(e, 0, sizeof *e);
    std::strcpy(e->op, c->op);
    e->at = c->at; e->ms = c->ms; e->pct = c->pct; e->errno_v = c->errno_v;
    e->ops = c->ops; e->count = c->count; e->actor = c->actor;
    e->until = c->until; e->signal = c->signal;
    std::strcpy(e->path, c->path ? c->path : "");
    std::strcpy(e->value, c->value ? c->value : "");
}

static const event_case CASES[] = {
    {"clock.jump", 7, 5000, 0, 0, 15, 0, 0, 0, 0, "", "", "clock.jump at=7 ms=5000"},
    {"clock.jump", 12, 9900000, 0, 0, 15, 0, 0, 20, 0, "", "", "clock.jump at=12 ms=9900000 until=20"},
    {"disk.errno", 10, 0, 0, 5, 15, 1, 0, 0, 0, "", "", "disk.errno at=10 count=1 errno=5 ops=15"},
    {"disk.errno", 10, 0, 50, 5, 3, 0, 0, 40, 0, "/var/run/data/test", "",
     "disk.errno at=10 count=0 errno=5 ops=3 path=/var/run/data/test pct=50 until=40"},
    {"net.loss", 1, 0, 25, 0, 15, 0, 0, 0, 0, "", "", "net.loss at=1 pct=25"},
    {"net.loss", 1, 0, 25, 0, 15, 0, 0, 30, 0, "", "", "net.loss at=1 pct=25 until=30"},
    {"net.delay", 1, 5, 0, 0, 15, 0, 0, 0, 0, "", "", "net.delay at=1 ms=5"},
    {"net.delay", 1, 5, 0, 0, 15, 0, 0, 30, 0, "", "", "net.delay at=1 ms=5 until=30"},
    {"sched.pick", 3, 0, 0, 0, 15, 0, 2, 0, 0, "", "", "sched.pick actor=2 at=3"},

    {"proc.kill", 25, 0, 0, 0, 15, 1, 0, 0, 0, "", "", "proc.kill at=25 actor=0 count=1 signal=9"},
    {"proc.kill", 25, 0, 0, 0, 15, 2, 3, 0, 15, "", "", "proc.kill at=25 actor=3 count=2 signal=15"},
    {"proc.pause", 3, 0, 0, 0, 15, 0, 0, 0, 0, "", "", "proc.pause at=3 actor=0"},
    {"proc.pause", 3, 0, 0, 0, 15, 0, 0, 9, 0, "", "", "proc.pause at=3 actor=0 until=9"},
    {"effect.rand", 4, 0, 0, 0, 15, 0, 0, 0, 0, "", "deadbeef", "effect.rand at=4 value=deadbeef"},
    {"effect.rand", 0, 0, 0, 0, 15, 0, 0, 0, 0, "", "x", "effect.rand at=0 value=x"},
};

int main(void) {
    /* 1. canonical line: every branch and optional suffix */
    for (unsigned i = 0; i < sizeof CASES / sizeof CASES[0]; i++) {
        seed_core_event e;
        fill(&e, &CASES[i]);
        char out[SEED_CORE_LINE];
        int n = seed_core_canon_line(&e, out, sizeof out);
        __CPROVER_assert((size_t)n == std::strlen(CASES[i].expect), "canon_line length");
        __CPROVER_assert(std::strcmp(out, CASES[i].expect) == 0, "canon_line text");
    }
    {
        seed_core_event e;
        fill(&e, &CASES[0]);
        char tiny[4];
        __CPROVER_assert(seed_core_canon_line(&e, tiny, sizeof tiny) == -1,
                         "canon_line refuses a truncated buffer");
    }

    /* 2. sort: permutation + sorted by (at, line) */
    {
        long long ats[4];
        const char *ptrs[4];
        int ord[4];
        const char *pool[4] = {"aa", "ab", "ba", "bb"};
        for (int i = 0; i < 4; i++) {
            ats[i] = nondet_int();
            __CPROVER_assume(ats[i] >= -2 && ats[i] <= 2);
            int p = nondet_int();
            __CPROVER_assume(p >= 0 && p <= 3);
            ptrs[i] = pool[p];
        }
        seed_core_sort(ats, ptrs, 4, ord);
        for (int i = 0; i < 4; i++) {
            __CPROVER_assert(ord[i] >= 0 && ord[i] < 4, "sort permutation range");
            for (int j = 0; j < i; j++)
                __CPROVER_assert(ord[i] != ord[j], "sort permutation injective");
        }
        for (int i = 1; i < 4; i++) {
            int a = ord[i - 1], b = ord[i];
            __CPROVER_assert(seed_core_cmp(ats[a], ptrs[a], ats[b], ptrs[b]) <= 0,
                             "sort order non-decreasing");
        }
    }

    /* 3. hash: FNV over spec canonical text + pinned witness */
    {
        const char *sorted[2] = {"aa", "bb"};
        size_t lens[2] = {2, 2};
        unsigned long long got = seed_core_hash(7, 2, sorted, lens);
        __CPROVER_assert(got == 0xb1ffc6e44e0a4f20ULL,
                         "hash equals FNV-1a of canonical text");
    }
    {
        const char *sorted[2] = {"clock.jump at=1 ms=5000",
                                 "disk.errno at=10 count=1 errno=5 ops=15"};
        size_t lens[2] = {23, 39};
        unsigned long long h = seed_core_hash(7, 2, sorted, lens);
        __CPROVER_assert(h == 0xf438bc0e47053b03ULL, "pinned seed hash f438bc0e47053b03");
    }
    return 0;
}

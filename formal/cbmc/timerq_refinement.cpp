/* timerq_refinement.cpp — CBMC refinement checks of shared/timerq_core.h against
 * formal/TimerQ.lean (sorted expiry key, min-due selection, cancel/re-arm,
 * periodic deadline + interval). Bounded to TQ_MAX = 4 entries. */
#include <stdint.h>
#include "../../shared/timerq_core.h"

static void check_sorted(const tq_t *q) {
    __CPROVER_assert(q->n >= 0 && q->n <= TQ_MAX, "n within capacity");
    for (int i = 0; i + 1 < q->n; i++)
        __CPROVER_assert(tq_key_le(&q->e[i], &q->e[i + 1]), "adjacent keys ordered");
}

static int count_id(const tq_t *q, uint64_t id) {
    int c = 0;
    for (int i = 0; i < q->n; i++)
        if (q->e[i].id == id) c++;
    return c;
}

int main(void) {
    tq_t q;
    tq_init(&q, 100);
    __CPROVER_assert(q.n == 0, "init empty");

    /* arm: inserts by id, deadline; equal deadlines keep insertion order */
    int a1 = tq_arm(&q, 1, 110, 0);
    int a2 = tq_arm(&q, 2, 110, 0);
    int a3 = tq_arm(&q, 3, 105, 0);
    __CPROVER_assert(a1 == 1 && a2 == 1 && a3 == 1, "arms succeed");
    check_sorted(&q);
    __CPROVER_assert(q.e[0].id == 3, "earlier deadline first");
    __CPROVER_assert(q.e[1].id == 1 && q.e[2].id == 2, "equal deadlines in insertion order");
    __CPROVER_assert(count_id(&q, 1) == 1 && count_id(&q, 2) == 1 && count_id(&q, 3) == 1,
                     "ids unique");

    /* re-arm replaces the entry and takes a fresh insertion number */
    uint64_t seq_before = q.next_seq;
    tq_arm(&q, 1, 120, 0);
    check_sorted(&q);
    __CPROVER_assert(count_id(&q, 1) == 1, "re-arm keeps one entry per id");
    __CPROVER_assert(q.next_seq == seq_before + 1, "re-arm takes a fresh seq");
    __CPROVER_assert(q.e[q.n - 1].id == 1 && q.e[q.n - 1].deadline == 120 &&
                     q.e[q.n - 1].seq == seq_before, "re-armed entry carries the new key");

    /* cancel removes */
    tq_cancel(&q, 2);
    __CPROVER_assert(count_id(&q, 2) == 0, "cancel removes the id");
    check_sorted(&q);

    /* arbitrary (nondet) 4-timer state: due selection is the min-due entry */
    tq_t r;
    uint64_t clock_nd, d1, d2, d3, d4;
    r.clock = clock_nd;
    tq_init(&r, clock_nd);
    tq_arm(&r, 11, d1, 0);
    tq_arm(&r, 12, d2, 0);
    tq_arm(&r, 13, d3, 0);
    tq_arm(&r, 14, d4, 0);
    check_sorted(&r);
    int di = tq_due_index(&r);
    if (di < 0) {
        for (int k = 0; k < r.n; k++)
            __CPROVER_assert(!(r.e[k].deadline <= r.clock), "no entry due when index -1");
    } else {
        __CPROVER_assert(r.e[di].deadline <= r.clock, "due index is due");
        for (int k = 0; k < r.n; k++)
            __CPROVER_assert(!(r.e[k].deadline <= r.clock) || tq_key_le(&r.e[di], &r.e[k]),
                             "due index is the minimum-due key");
    }
    uint64_t exp_id = (di >= 0) ? r.e[di].id : 0;
    uint64_t fid = 0, fnow = 0;
    int fired = tq_step(&r, &fid, &fnow);
    __CPROVER_assert(fired == (di >= 0 ? 1 : 0), "step fires iff a timer is due");
    __CPROVER_assert(fired == 0 || (fid == exp_id && fnow == r.clock), "step fires the min-due id");
    __CPROVER_assert(fired == 0 || count_id(&r, fid) == 0, "one-shot fired timer is removed");
    check_sorted(&r);

    /* periodic timer: fires and re-arms at deadline + interval with a fresh seq */
    tq_t p;
    tq_init(&p, 5);
    tq_arm(&p, 9, 5, 7);
    uint64_t p_next = p.next_seq;
    uint64_t pid = 0, pnow = 0;
    int pfired = tq_step(&p, &pid, &pnow);
    __CPROVER_assert(pfired == 1 && pid == 9 && pnow == 5, "periodic fires at its deadline");
    __CPROVER_assert(count_id(&p, 9) == 1, "periodic stays queued");
    __CPROVER_assert(p.e[0].deadline == 12 && p.e[0].seq == p_next && p.e[0].interval == 7,
                     "periodic re-armed at deadline + interval");
    __CPROVER_assert(p.next_seq == p_next + 1, "periodic re-arm takes a fresh seq");
    check_sorted(&p);

    /* nothing due: step returns 0 and leaves the queue intact */
    tq_t z;
    tq_init(&z, 1);
    tq_arm(&z, 5, 50, 0);
    uint64_t zid = 0, znow = 0;
    int zfired = tq_step(&z, &zid, &znow);
    __CPROVER_assert(zfired == 0, "nothing due does not fire");
    __CPROVER_assert(z.n == 1 && z.e[0].id == 5 && z.e[0].deadline == 50, "queue unchanged");
    return 0;
}

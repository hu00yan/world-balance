/* timerq_core.h — fixed-capacity virtual timer queue (pure C, shared with the
 * CBMC refinement proof in formal/cbmc/timerq_refinement.cpp).
 *
 * Mirrors formal/TimerQ.lean (TMR-2, N-4 remainder):
 *   - entries are kept sorted by (deadline, seq) — the expiry key;
 *   - tq_arm(id, deadline, interval) replaces any entry with that id and takes a
 *     fresh insertion number seq = next_seq;
 *   - tq_cancel(id) removes the entry;
 *   - tq_due_index(q) is the first entry with deadline <= clock (-1 if none);
 *   - tq_step(q, &id, &now) fires that minimum-due timer: a one-shot entry is
 *     removed, a periodic entry is re-armed at deadline + interval with a fresh
 *     insertion number. Returns 1 if a timer fired, 0 otherwise.
 */
#ifndef DETSIM_TIMERQ_CORE_H
#define DETSIM_TIMERQ_CORE_H
#include <stdint.h>

#define TQ_MAX 4

typedef struct {
    uint64_t id;
    uint64_t deadline;
    uint64_t seq;
    uint64_t interval;
} tq_entry;

typedef struct {
    tq_entry e[TQ_MAX];   /* e[0..n-1] sorted by (deadline, seq) */
    int n;
    uint64_t clock;
    uint64_t next_seq;
} tq_t;

static inline void tq_init(tq_t *q, uint64_t clock) {
    q->n = 0;
    q->clock = clock;
    q->next_seq = 0;
}

/* strict expiry-key order: deadline first, insertion number breaks ties */
static inline int tq_key_lt(const tq_entry *a, const tq_entry *b) {
    if (a->deadline != b->deadline) return a->deadline < b->deadline;
    return a->seq < b->seq;
}

static inline int tq_key_le(const tq_entry *a, const tq_entry *b) {
    return !tq_key_lt(b, a);
}

static inline void tq_remove_at(tq_t *q, int i) {
    for (int j = i; j + 1 < q->n; j++) q->e[j] = q->e[j + 1];
    q->n = q->n - 1;
}

/* sorted insert of `c`; assumes q->n < TQ_MAX */
static inline void tq_insert(tq_t *q, tq_entry c) {
    int i = q->n;
    while (i > 0 && tq_key_lt(&c, &q->e[i - 1])) {
        q->e[i] = q->e[i - 1];
        i--;
    }
    q->e[i] = c;
    q->n = q->n + 1;
}

/* 1 if armed, 0 if the queue is full (after removing the old id slot) */
static inline int tq_arm(tq_t *q, uint64_t id, uint64_t deadline, uint64_t interval) {
    for (int i = 0; i < q->n; i++) {
        if (q->e[i].id == id) { tq_remove_at(q, i); break; }
    }
    if (q->n >= TQ_MAX) return 0;
    tq_entry c;
    c.id = id;
    c.deadline = deadline;
    c.interval = interval;
    c.seq = q->next_seq;
    q->next_seq = q->next_seq + 1;
    tq_insert(q, c);
    return 1;
}

static inline void tq_cancel(tq_t *q, uint64_t id) {
    for (int i = 0; i < q->n; i++) {
        if (q->e[i].id == id) { tq_remove_at(q, i); return; }
    }
}

/* index of the first due entry, or -1 */
static inline int tq_due_index(const tq_t *q) {
    for (int i = 0; i < q->n; i++) {
        if (q->e[i].deadline <= q->clock) return i;
    }
    return -1;
}

/* fire the minimum-due timer; returns 1 if one fired, 0 if none was due */
static inline int tq_step(tq_t *q, uint64_t *out_id, uint64_t *out_now) {
    int i = tq_due_index(q);
    if (i < 0) return 0;
    tq_entry f = q->e[i];
    *out_id = f.id;
    *out_now = q->clock;
    tq_remove_at(q, i);
    if (f.interval != 0) {
        tq_entry c;
        c.id = f.id;
        c.deadline = f.deadline + f.interval;
        c.interval = f.interval;
        c.seq = q->next_seq;
        q->next_seq = q->next_seq + 1;
        tq_insert(q, c);
    }
    return 1;
}

#endif

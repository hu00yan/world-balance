/* effect_core.h — C twin of wb::EffectHandle for the in-process harness.
 * Same transitions as src/wb/effect_handle.hpp and formal/EffectHandle.lean:
 * consume appends one fresh answer, suspend is an identity, rollback truncates,
 * fork copies the snapshot into two independent branches. */
#ifndef DETSIM_EFFECT_CORE_H
#define DETSIM_EFFECT_CORE_H
#include <stdint.h>

#define EH_MAX 128
typedef struct { uint64_t tbl[EH_MAX]; int len; int live; } eh_handle;

static inline eh_handle eh_create(void) {
    eh_handle h; h.len = 0; h.live = 1; return h;
}
static inline eh_handle eh_consume(eh_handle h, uint64_t answer) {
    if (h.live && h.len < EH_MAX) h.tbl[h.len++] = answer;
    return h;
}
static inline eh_handle eh_suspend(eh_handle h) { return h; }
static inline eh_handle eh_rollback(eh_handle h, int prefix_len) {
    if (h.live && prefix_len >= 0 && prefix_len < h.len) h.len = prefix_len;
    return h;
}
static inline void eh_fork(eh_handle h, eh_handle *a, eh_handle *b) {
    if (a) *a = h;
    if (b) *b = h;
    h.live = 0;
}
#endif

/* ptrace_state.h — pure event-selection / state-machine core for the tracer.
 * Refines the per-syscall decision loops in harness/src/detsim_ptrace.c.
 * CBMC proof: formal/cbmc/ptrace_state_refinement.cpp. */
#ifndef DETSIM_PTRACE_STATE_H
#define DETSIM_PTRACE_STATE_H
#include "fault_core.h"
#include "trace_decide.h"

enum ps_kind {
  PS_CLOCK_JUMP = 1, PS_DISK_ERRNO = 2, PS_NET_LOSS = 3, PS_NET_DELAY = 4,
  PS_PROC_KILL = 5, PS_PROC_PAUSE = 6, PS_SCHED_PICK = 7, PS_EFFECT = 8
};
#define PS_MAX_EVENTS 128

typedef struct {
  int kind;
  unsigned long long at, until, count, pct, fired;
  int ops;
  unsigned long long value;
  unsigned long long actor, signal;
} ps_event;

typedef struct {
  ps_event ev[PS_MAX_EVENTS];
  int n;
  unsigned long long seq;
  unsigned long long seed;
} ps_plan;

static inline void ps_init(ps_plan *p, unsigned long long seed) {
  p->n = 0; p->seq = 0; p->seed = seed;
}

static inline void ps_push(ps_plan *p, ps_event e) {
  if (p->n < PS_MAX_EVENTS) p->ev[p->n++] = e;
}

static inline void ps_next_seq(ps_plan *p) { p->seq++; }

/* glob matcher used by disk.errno path filters: * and ? only */
static inline int ps_glob_match(const char *pat, const char *s) {
  while (*pat) {
    if (*pat == '*') {
      while (*pat == '*') pat++;
      if (!*pat) return 1;
      for (; *s; s++) if (ps_glob_match(pat, s)) return 1;
      return 0;
    }
    if (*pat == '?') {
      if (!*s) return 0;
      pat++; s++; continue;
    }
    if (*pat != *s) return 0;
    pat++; s++;
  }
  return *s == 0;
}

static inline int ps_active(const ps_event *e, unsigned long long seq) {
  return fc_window_active(seq, e->at, e->until);
}

/* First unfired active clock.jump: index or -1. */
static inline int ps_clock_jump_idx(ps_plan *p) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind != PS_CLOCK_JUMP || e->fired || !ps_active(e, p->seq)) continue;
    e->fired = 1;
    return i;
  }
  return -1;
}

static inline unsigned long long ps_clock_jump(ps_plan *p) {
  int i = ps_clock_jump_idx(p);
  return i < 0 ? 0 : p->ev[i].value;
}

/* Mark all active net.loss events fired; returns last active index or -1. */
static inline int ps_net_loss_apply(ps_plan *p) {
  int chosen = -1;
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_NET_LOSS && ps_active(e, p->seq)) { chosen = i; e->fired = 1; }
  }
  return chosen;
}

/* Mark all active net.delay events fired; returns last active index or -1. */
static inline int ps_net_delay_apply(ps_plan *p) {
  int chosen = -1;
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_NET_DELAY && ps_active(e, p->seq)) { chosen = i; e->fired = 1; }
  }
  return chosen;
}

/* Last active net.loss index or -1. */
static inline int ps_net_loss_idx(ps_plan *p) {
  int chosen = -1;
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_NET_LOSS && ps_active(e, p->seq)) chosen = i;
  }
  return chosen;
}

static inline unsigned long long ps_net_loss(ps_plan *p) {
  int i = ps_net_loss_idx(p);
  if (i < 0) return 0;
  p->ev[i].fired = 1;
  return p->ev[i].value;
}

/* Last active net.delay index or -1. */
static inline int ps_net_delay_idx(ps_plan *p) {
  int chosen = -1;
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_NET_DELAY && ps_active(e, p->seq)) chosen = i;
  }
  return chosen;
}

static inline unsigned long long ps_net_delay(ps_plan *p) {
  int i = ps_net_delay_idx(p);
  if (i < 0) return 0;
  p->ev[i].fired = 1;
  return p->ev[i].value;
}

/* First matching disk.errno event; path_ok may prefilter by index. */
static inline int ps_disk_errno_idx(ps_plan *p, int nr, long fd,
                                    const unsigned char *path_ok) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind != PS_DISK_ERRNO || e->value == 0) continue;
    if (!ps_active(e, p->seq)) continue;
    if (!fc_count_allows(e->fired, e->count)) continue;
    if (e->pct > 0 && !fc_pct_fires(e->pct, p->seed, p->seq)) continue;
    if (td_is_stdio(nr, fd)) continue;
    if (!td_disk_op_matches(e->ops, nr)) continue;
    if (path_ok && !path_ok[i]) continue;
    e->fired++;
    return i;
  }
  return -1;
}

static inline unsigned long long ps_disk_errno(ps_plan *p, int nr, long fd) {
  int i = ps_disk_errno_idx(p, nr, fd, NULL);
  return i < 0 ? 0 : p->ev[i].value;
}

/* First active sched.pick / effect event. */
static inline int ps_sched_pick_idx(ps_plan *p) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_SCHED_PICK && ps_active(e, p->seq)) return i;
  }
  return -1;
}

static inline int ps_effect_idx(ps_plan *p) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind == PS_EFFECT && ps_active(e, p->seq)) return i;
  }
  return -1;
}

/* First active proc.pause at matching actor. */
static inline int ps_proc_pause_idx(ps_plan *p, unsigned long long actor) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind != PS_PROC_PAUSE || e->fired || !ps_active(e, p->seq)) continue;
    if (e->actor != actor || e->until == 0) continue;
    return i;
  }
  return -1;
}

static inline unsigned long long ps_proc_pause(ps_plan *p, unsigned long long actor) {
  int i = ps_proc_pause_idx(p, actor);
  if (i < 0) return 0;
  p->ev[i].fired = 1;
  return p->ev[i].until;
}

/* First active proc.kill for actor. */
static inline int ps_proc_kill_idx(ps_plan *p, unsigned long long actor) {
  for (int i = 0; i < p->n; i++) {
    ps_event *e = &p->ev[i];
    if (e->kind != PS_PROC_KILL || !ps_active(e, p->seq)) continue;
    if (!fc_count_allows(e->fired, e->count)) continue;
    if (e->actor != actor) continue;
    return i;
  }
  return -1;
}

static inline unsigned long long ps_proc_kill_signal(const ps_event *e) {
  return e->signal ? e->signal : 9;
}

static inline unsigned long long ps_proc_kill(ps_plan *p, unsigned long long actor) {
  int i = ps_proc_kill_idx(p, actor);
  if (i < 0) return 0;
  p->ev[i].fired++;
  return ps_proc_kill_signal(&p->ev[i]);
}
#endif

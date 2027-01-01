/* ptrace_adapter.h — bridge ds_plan_ev <-> ps_plan for the tracer.
 * No decision logic lives here: it only copies fields and calls
 * shared/ptrace_state.h. */
#ifndef DETSIM_PTRACE_ADAPTER_H
#define DETSIM_PTRACE_ADAPTER_H
#include "../harness/src/detsim.h"
#include "ptrace_state.h"

static inline int ps_kind_of_ds(ds_pev_kind k) {
  switch (k) {
    case DS_PEV_CLOCK_JUMP: return PS_CLOCK_JUMP;
    case DS_PEV_DISK_ERRNO: return PS_DISK_ERRNO;
    case DS_PEV_NET_LOSS: return PS_NET_LOSS;
    case DS_PEV_NET_DELAY: return PS_NET_DELAY;
    case DS_PEV_PROC_KILL: return PS_PROC_KILL;
    case DS_PEV_PROC_PAUSE: return PS_PROC_PAUSE;
    case DS_PEV_SCHED_PICK: return PS_SCHED_PICK;
    case DS_PEV_EFFECT: return PS_EFFECT;
    default: return 0;
  }
}

static inline void ps_load_ds_plan(ps_plan *pp, ds_plan_ev *evs, int n,
                                   unsigned long long seq, unsigned long long seed) {
  ps_init(pp, seed);
  pp->seq = seq;
  for (int i = 0; i < n && i < PS_MAX_EVENTS; i++) {
    ps_event e;
    e.kind = ps_kind_of_ds(evs[i].kind);
    e.at = (unsigned long long)evs[i].at;
    e.until = (unsigned long long)evs[i].until;
    e.count = (unsigned long long)evs[i].count;
    e.pct = (unsigned long long)evs[i].pct;
    e.fired = (unsigned long long)evs[i].fired;
    e.ops = (int)evs[i].ops;
    e.value = (unsigned long long)(evs[i].kind == DS_PEV_CLOCK_JUMP ? evs[i].ms :
                                  evs[i].kind == DS_PEV_NET_LOSS ? evs[i].pct :
                                  evs[i].kind == DS_PEV_NET_DELAY ? evs[i].ms :
                                  evs[i].kind == DS_PEV_DISK_ERRNO ? evs[i].err : 0);
    e.actor = (unsigned long long)evs[i].actor;
    e.signal = (unsigned long long)evs[i].signal;
    ps_push(pp, e);
  }
}

static inline void ps_store_fired(const ps_plan *pp, ds_plan_ev *evs, int n) {
  for (int i = 0; i < n && i < pp->n; i++) evs[i].fired = (int)pp->ev[i].fired;
}

static inline int ds_ps_clock_jump_idx(ds_plan_ev *evs, int n, unsigned long long seq,
                                       unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_clock_jump_idx(&pp);
  ps_store_fired(&pp, evs, n);
  return i;
}

static inline int ds_ps_net_loss_idx(ds_plan_ev *evs, int n, unsigned long long seq,
                                     unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_net_loss_idx(&pp);
  ps_store_fired(&pp, evs, n);
  return i;
}

static inline int ds_ps_net_delay_idx(ds_plan_ev *evs, int n, unsigned long long seq,
                                      unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_net_delay_idx(&pp);
  ps_store_fired(&pp, evs, n);
  return i;
}
static inline int ds_ps_net_loss_apply(ds_plan_ev *evs, int n, unsigned long long seq,
                                       unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_net_loss_apply(&pp);
  ps_store_fired(&pp, evs, n);
  return i;
}

static inline int ds_ps_net_delay_apply(ds_plan_ev *evs, int n, unsigned long long seq,
                                        unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_net_delay_apply(&pp);
  ps_store_fired(&pp, evs, n);
  return i;
}

static inline int ds_ps_disk_errno_apply(ds_plan_ev *evs, int n, int nr, long fd,
                                         const unsigned char *path_ok,
                                         unsigned long long seq, unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  int i = ps_disk_errno_idx(&pp, nr, fd, path_ok);
  ps_store_fired(&pp, evs, n);
  return i;
}

static inline int ds_ps_proc_pause_idx(ds_plan_ev *evs, int n, unsigned long long actor,
                                       unsigned long long seq, unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  return ps_proc_pause_idx(&pp, actor);
}

static inline int ds_ps_proc_kill_idx(ds_plan_ev *evs, int n, unsigned long long actor,
                                      unsigned long long seq, unsigned long long seed) {
  ps_plan pp;
  ps_load_ds_plan(&pp, evs, n, seq, seed);
  return ps_proc_kill_idx(&pp, actor);
}
#endif

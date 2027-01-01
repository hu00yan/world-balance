#include <stdio.h>
#include <stdint.h>
#include "../../shared/ptrace_state.h"

static int kind_to_ps(int k) {
  switch (k) {
    case 1: return PS_CLOCK_JUMP;
    case 2: return PS_DISK_ERRNO;
    case 3: return PS_NET_LOSS;
    case 4: return PS_NET_DELAY;
    case 5: return PS_PROC_KILL;
    case 6: return PS_PROC_PAUSE;
    case 7: return PS_SCHED_PICK;
    case 8: return PS_EFFECT;
    default: return 0;
  }
}

int main(void) {
  int cases = 0;
  if (scanf("%d", &cases) != 1) return 2;
  for (int ci = 0; ci < cases; ci++) {
    unsigned long long seq; int n;
    if (scanf("%llu %d", &seq, &n) != 2) return 2;
    ps_plan base; ps_init(&base, 7); base.seq = seq;
    unsigned char path_ok[PS_MAX_EVENTS];
    for (int i = 0; i < n; i++) {
      int k; unsigned long long s, t;
      if (scanf("%d %llu %llu", &k, &s, &t) != 3) return 2;
      ps_event e;
      e.kind = kind_to_ps(k);
      e.at = s;
      e.until = t ? t : (e.kind == PS_PROC_PAUSE ? ~0ULL : 0);
      e.count = 0; e.pct = 0; e.fired = 0; e.ops = 15;
      e.value = 1; e.actor = 0; e.signal = 0;
      ps_push(&base, e); path_ok[i] = 1;
    }
    ps_plan p = base; int a = ps_clock_jump_idx(&p);
    p = base; int b = ps_disk_errno_idx(&p, TD_NR_write, 4, path_ok);
    p = base; int c = ps_net_loss_apply(&p);
    p = base; int d = ps_net_delay_apply(&p);
    p = base; int f = ps_proc_kill_idx(&p, 0);
    p = base; int g = ps_proc_pause_idx(&p, 0);
    p = base; int h = ps_sched_pick_idx(&p);
    p = base; int i2 = ps_effect_idx(&p);
    printf("%d %d %d %d %d %d %d %d %d\n", ci, a, b, c, d, f, g, h, i2);
  }
  return 0;
}

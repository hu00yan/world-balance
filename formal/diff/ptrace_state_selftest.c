#include <stdio.h>
#include <stdint.h>
#include "../../shared/ptrace_state.h"

int main(void) {
  int cases = 0;
  if (scanf("%d", &cases) != 1) return 2;
  for (int ci = 0; ci < cases; ci++) {
    unsigned long long seq, seed; int n;
    if (scanf("%llu %llu %d", &seq, &seed, &n) != 3) return 2;
    ps_plan base; ps_init(&base, seed); base.seq = seq;
    unsigned char path_ok[PS_MAX_EVENTS];
    for (int i = 0; i < n; i++) {
      ps_event e; int po;
      if (scanf("%d %llu %llu %llu %llu %llu %d %llu %llu %llu %d",
                &e.kind, &e.at, &e.until, &e.count, &e.pct, &e.fired,
                &e.ops, &e.value, &e.actor, &e.signal, &po) != 11) return 2;
      ps_push(&base, e); path_ok[i] = (unsigned char)po;
    }
    ps_plan p = base; int idx = ps_clock_jump_idx(&p);
    unsigned long long cv = idx < 0 ? 0 : p.ev[idx].value;
    p = base; int nli = ps_net_loss_apply(&p);
    unsigned long long np = nli < 0 ? 0 : p.ev[nli].value;
    p = base; int ndi = ps_net_delay_apply(&p);
    unsigned long long nm = ndi < 0 ? 0 : p.ev[ndi].value;
    p = base; int di = ps_disk_errno_idx(&p, TD_NR_write, 4, path_ok);
    unsigned long long dv = di < 0 ? 0 : p.ev[di].value;
    p = base; int ppi = ps_proc_pause_idx(&p, 0);
    unsigned long long pu = ppi < 0 ? 0 : p.ev[ppi].until;
    p = base; int pki = ps_proc_kill_idx(&p, 0);
    unsigned long long sig = pki < 0 ? 0 : ps_proc_kill_signal(&p.ev[pki]);
    p = base;
    ps_clock_jump_idx(&p);
    ps_net_loss_apply(&p);
    ps_net_delay_apply(&p);
    (void)ps_disk_errno_idx(&p, TD_NR_write, 4, path_ok);
    int pp2 = ps_proc_pause_idx(&p, 0);
    if (pp2 >= 0) p.ev[pp2].fired = 1;
    int pk2 = ps_proc_kill_idx(&p, 0);
    if (pk2 >= 0) p.ev[pk2].fired++;
    unsigned long long mask = 0;
    for (int i = 0; i < n; i++) if (p.ev[i].fired) mask |= (1ULL << i);
    p = base; int spi = ps_sched_pick_idx(&p);
    p = base; int efi = ps_effect_idx(&p);
    printf("%d %d %llu %d %llu %d %llu %d %llu %d %llu %d %llu %llu %d %d\n",
           ci, idx, cv, nli, np, ndi, nm, di, dv, ppi, pu, pki, sig, mask, spi, efi);
  }
  int globs = 0;
  if (scanf("%d", &globs) == 1) {
    for (int gi = 0; gi < globs; gi++) {
      char pat[128], str[128];
      if (scanf("%127s %127s", pat, str) != 2) return 2;
      printf("G %d %d\n", gi, ps_glob_match(pat, str));
    }
  }
  return 0;
}

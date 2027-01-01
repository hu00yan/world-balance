#include <stdint.h>
#include "../../shared/ptrace_state.h"

int main(void) {
  ps_plan p;
  ps_init(&p, 7);
  ps_event cj = {PS_CLOCK_JUMP, 2, 0, 0, 0, 0, 0, 5000};
  ps_event nl = {PS_NET_LOSS, 1, 5, 0, 0, 0, 0, 20};
  ps_event nl2 = {PS_NET_LOSS, 1, 9, 0, 0, 0, 0, 50};
  ps_event nd = {PS_NET_DELAY, 1, 0, 0, 0, 0, 0, 5};
  ps_event d1 = {PS_DISK_ERRNO, 1, 0, 1, 0, 0, 15, 5};
  ps_event d2 = {PS_DISK_ERRNO, 1, 0, 1, 0, 0, 15, 7};
  ps_event pp = {PS_PROC_PAUSE, 1, 4, 0, 0, 0, 0, 0, 0, 0};
  ps_event pk = {PS_PROC_KILL, 1, 0, 1, 0, 0, 0, 0, 0, 1};
  ps_push(&p, cj); ps_push(&p, nl); ps_push(&p, nl2); ps_push(&p, nd);
  ps_push(&p, d1); ps_push(&p, d2); ps_push(&p, pp); ps_push(&p, pk);

  ps_next_seq(&p); ps_next_seq(&p); /* seq = 2 */
  __CPROVER_assert(p.seq == 2, "seq advances");
  __CPROVER_assert(ps_clock_jump(&p) == 5000, "clock.jump fires at/after at");
  __CPROVER_assert(ps_clock_jump(&p) == 0, "clock.jump fires once");
  __CPROVER_assert(ps_net_loss(&p) == 50, "net.loss last match wins");
  __CPROVER_assert(ps_net_delay(&p) == 5, "net.delay active");
  __CPROVER_assert(ps_disk_errno(&p, TD_NR_write, 4) == 5, "disk first match wins");
  __CPROVER_assert(ps_disk_errno(&p, TD_NR_write, 4) == 7, "disk count allows second");
  __CPROVER_assert(ps_disk_errno(&p, TD_NR_write, 4) == 0, "disk exhausted");
  __CPROVER_assert(ps_disk_errno(&p, TD_NR_write, 1) == 0, "disk stdio skipped");
  ps_plan p2; ps_init(&p2, 7);
  ps_event pd1 = {PS_DISK_ERRNO, 1, 0, 1, 0, 0, 15, 5};
  ps_event pd2 = {PS_DISK_ERRNO, 1, 0, 1, 0, 0, 15, 7};
  ps_push(&p2, pd1); ps_push(&p2, pd2); ps_next_seq(&p2);
  unsigned char pok[8] = {1, 0, 1, 1, 1, 1, 1, 1};
  __CPROVER_assert(ps_disk_errno_idx(&p2, TD_NR_write, 4, pok) == 0, "disk path filter allows first");
  __CPROVER_assert(ps_proc_pause(&p, 0) == 4, "proc.pause actor 0");
  __CPROVER_assert(ps_proc_pause(&p, 0) == 0, "proc.pause fires once");
  __CPROVER_assert(ps_proc_kill(&p, 0) == 1, "proc.kill returns signal slot");
  __CPROVER_assert(ps_proc_kill(&p, 0) == 0, "proc.kill count exhausted");
  return 0;
}

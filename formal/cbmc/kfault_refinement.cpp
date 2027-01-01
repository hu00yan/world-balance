#include <stdint.h>
#include "../../shared/kfault_core.h"

int main(void) {
  kf_event e = {2, 5, 1, 0};
  kf_tid_state st = {1, 0};
  int f = 0;
  kf_step(&e, &st, 7, &f);
  __CPROVER_assert(f == 0, "before window does not fire");
  __CPROVER_assert(st.seq == 2 && st.fired == 0, "seq advances, fired unchanged");
  kf_step(&e, &st, 7, &f);
  __CPROVER_assert(f == 1, "open window fires at at=2");
  __CPROVER_assert(st.seq == 3 && st.fired == 1, "seq and fired advance");
  kf_tid_state s2 = {2, 0}; int f2 = 0;
  kf_event e2 = {2, 0, 1, 0};
  kf_step(&e2, &s2, 7, &f2);
  __CPROVER_assert(f2 == 1, "open window fires at at");
  __CPROVER_assert(s2.fired == 1, "count advances");
  kf_step(&e2, &s2, 7, &f2);
  __CPROVER_assert(f2 == 0, "count exhausted");
  kf_event e3 = {0, 10, 0, 50};
  kf_tid_state s3 = {0, 0}; int f3 = 0;
  kf_step(&e3, &s3, 7, &f3);
  int g3 = 0; kf_tid_state s3b = {0, 0}; kf_event e3b = {0, 10, 0, 50};
  kf_step(&e3b, &s3b, 7, &g3);
  __CPROVER_assert(f3 == g3, "pct decision deterministic for same seed/seq");
  return 0;
}

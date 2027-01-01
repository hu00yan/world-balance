#include <stdio.h>
#include "../../shared/ptrace_state.h"
int main(void) {
  int n = 0;
  if (scanf("%d", &n) != 1) return 2;
  for (int i = 0; i < n; i++) {
    char p[128], s[128];
    if (scanf("%127s %127s", p, s) != 2) return 2;
    printf("%d %d\n", i, ps_glob_match(p, s));
  }
  return 0;
}

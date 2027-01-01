/* fault_refinement.cpp — CBMC refinement of shared/fault_core.h against
 * formal/Fault.lean (windows, count, seeded pct roll, per-kind decisions). */
#include <stdint.h>
#include "../../shared/fault_core.h"

int main(void) {
    /* half-open window [start, stop), stop=0 open-ended */
    __CPROVER_assert(fc_window_active(7, 7, 0) == 1, "window open at start");
    __CPROVER_assert(fc_window_active(6, 7, 0) == 0, "window before start");
    __CPROVER_assert(fc_window_active(10, 3, 10) == 0, "window excludes stop");
    __CPROVER_assert(fc_window_active(9, 3, 10) == 1, "window inside closed");

    /* count: 0 unlimited, otherwise first count occurrences */
    __CPROVER_assert(fc_count_allows(0, 2) == 1, "count first occurrence");
    __CPROVER_assert(fc_count_allows(2, 2) == 0, "count exhausted");
    __CPROVER_assert(fc_count_allows(100, 0) == 1, "count zero unlimited");

    /* seeded pct roll: FNV-1a of little-endian (seed,seq), mod 100 */
    __CPROVER_assert(fc_roll(7, 1) == 55, "roll vector (7,1)");
    __CPROVER_assert(fc_roll(1, 37) == 89, "roll vector (1,37)");
    __CPROVER_assert(fc_roll(0, 0) == 21, "roll vector (0,0)");
    __CPROVER_assert(fc_pct_fires(0, 7, 1) == 0, "pct 0 never fires");
    __CPROVER_assert(fc_pct_fires(100, 7, 1) == 1, "pct 100 always fires");
    __CPROVER_assert(fc_pct_fires(56, 7, 1) == 1, "pct threshold fires below");
    __CPROVER_assert(fc_pct_fires(55, 7, 1) == 0, "pct threshold does not fire equal");
    return 0;
}

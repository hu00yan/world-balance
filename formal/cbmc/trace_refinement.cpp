/* trace_refinement.cpp — CBMC refinement of shared/trace_decide.h against the
 * tracer's syscall decision table (harness/src/detsim_ptrace.c). */
#include <stdint.h>
#include "../../shared/trace_decide.h"

int main(void) {
    /* classification: every known syscall has a documented kind */
    __CPROVER_assert(td_kind_of(TD_NR_clock_gettime) == TD_KIND_CLOCK_GETTIME, "kind clock_gettime");
    __CPROVER_assert(td_kind_of(TD_NR_gettimeofday) == TD_KIND_GETTIMEOFDAY, "kind gettimeofday");
    __CPROVER_assert(td_kind_of(TD_NR_time) == TD_KIND_TIME, "kind time");
    __CPROVER_assert(td_kind_of(TD_NR_getrandom) == TD_KIND_GETRANDOM, "kind getrandom");
    __CPROVER_assert(td_kind_of(TD_NR_nanosleep) == TD_KIND_SLEEP, "kind nanosleep");
    __CPROVER_assert(td_kind_of(TD_NR_sendto) == TD_KIND_SOCKIO, "kind sendto");
    __CPROVER_assert(td_kind_of(TD_NR_write) == TD_KIND_DISK, "kind write");
    __CPROVER_assert(td_kind_of(9999) == TD_KIND_OTHER, "kind unknown");

    /* virtual clock dispatch enabled */
    __CPROVER_assert(td_vclock_action(1, TD_NR_clock_gettime) == TD_ACT_CLOCK, "vclock gettime");
    __CPROVER_assert(td_vclock_action(1, TD_NR_gettimeofday) == TD_ACT_GTOD, "vclock gtod");
    __CPROVER_assert(td_vclock_action(1, TD_NR_time) == TD_ACT_TIME, "vclock time");
    __CPROVER_assert(td_vclock_action(1, TD_NR_getrandom) == TD_ACT_GETRANDOM, "vclock getrandom");
    __CPROVER_assert(td_vclock_action(1, TD_NR_clock_nanosleep) == TD_ACT_SKIP, "vclock clock_nanosleep");
    __CPROVER_assert(td_vclock_action(1, 9999) == TD_ACT_PASS, "vclock unknown passthrough");
    __CPROVER_assert(td_vclock_action(0, TD_NR_clock_gettime) == TD_ACT_PASS, "vclock disabled passthrough");
    __CPROVER_assert(!td_is_passthrough(1, TD_NR_clock_gettime), "known clock not silent passthrough");

    /* disk operations bitmask */
    __CPROVER_assert(td_disk_op_matches(1, TD_NR_write) == 1, "disk op write");
    __CPROVER_assert(td_disk_op_matches(2, TD_NR_fsync) == 1, "disk op fsync");
    __CPROVER_assert(td_disk_op_matches(4, TD_NR_openat) == 1, "disk op openat");
    __CPROVER_assert(td_disk_op_matches(8, TD_NR_pread64) == 1, "disk op pread");
    __CPROVER_assert(td_disk_op_matches(0, TD_NR_write) == 0, "disk op mask");
    __CPROVER_assert(td_is_stdio(TD_NR_write, 1) == 1, "stdio fd skipped");
    __CPROVER_assert(td_is_stdio(TD_NR_write, 3) == 0, "non-stdio fd");

    /* no silent passthrough for a fully enabled disk fault */
    __CPROVER_assert(td_disk_fires(15, TD_NR_write, 4, 1, 1, 1) == 1, "disk fires");
    __CPROVER_assert(td_disk_fires(15, TD_NR_write, 4, 0, 1, 1) == 0, "disk window gate");
    __CPROVER_assert(td_disk_fires(15, TD_NR_write, 4, 1, 0, 1) == 0, "disk count gate");
    __CPROVER_assert(td_disk_fires(15, TD_NR_write, 4, 1, 1, 0) == 0, "disk pct gate");
    __CPROVER_assert(td_disk_fires(15, TD_NR_write, 1, 1, 1, 1) == 0, "disk stdio skipped");
    __CPROVER_assert(td_netloss_fake_ret(TD_NR_recvfrom) == -11, "netloss EAGAIN for recv");
    return 0;
}

/* trace_decide.h — pure syscall-decision core for the ptrace tracer.
 * Mirrors the action selection in harness/src/detsim_ptrace.c; CBMC refinement
 * is formal/cbmc/trace_refinement.cpp. */
#ifndef DETSIM_TRACE_DECIDE_H
#define DETSIM_TRACE_DECIDE_H
#include <stdint.h>

enum td_nr {
  TD_NR_read = 0, TD_NR_write = 1, TD_NR_open = 2, TD_NR_pread64 = 17,
  TD_NR_pwrite64 = 18, TD_NR_nanosleep = 35, TD_NR_pause = 34,
  TD_NR_sendto = 44, TD_NR_recvfrom = 45, TD_NR_sendmsg = 46, TD_NR_recvmsg = 47,
  TD_NR_fsync = 74, TD_NR_fdatasync = 75, TD_NR_gettimeofday = 96,
  TD_NR_time = 201, TD_NR_clock_gettime = 228, TD_NR_clock_nanosleep = 230,
  TD_NR_openat = 257, TD_NR_fsync_range = 277, TD_NR_getrandom = 318
};

enum td_act { TD_ACT_PASS = 0, TD_ACT_SKIP, TD_ACT_CLOCK, TD_ACT_GTOD, TD_ACT_TIME, TD_ACT_GETRANDOM };
enum td_kind {
  TD_KIND_OTHER = 0, TD_KIND_CLOCK_GETTIME, TD_KIND_GETTIMEOFDAY,
  TD_KIND_TIME, TD_KIND_GETRANDOM, TD_KIND_SLEEP, TD_KIND_SOCKIO,
  TD_KIND_DISK
};

static inline int td_is_sockio(int nr) {
  return nr == TD_NR_sendto || nr == TD_NR_recvfrom || nr == TD_NR_sendmsg || nr == TD_NR_recvmsg;
}

static inline int td_disk_op_matches(int ops, int nr) {
  if ((ops & 1) && (nr == TD_NR_write || nr == TD_NR_pwrite64)) return 1;
  if ((ops & 2) && (nr == TD_NR_fsync || nr == TD_NR_fdatasync || nr == TD_NR_fsync_range)) return 1;
  if ((ops & 4) && (nr == TD_NR_open || nr == TD_NR_openat)) return 1;
  if ((ops & 8) && (nr == TD_NR_read || nr == TD_NR_pread64)) return 1;
  return 0;
}

static inline int td_is_stdio(int nr, long fd) {
  int disk = nr == TD_NR_read || nr == TD_NR_write || nr == TD_NR_pread64 ||
             nr == TD_NR_pwrite64 || nr == TD_NR_fsync || nr == TD_NR_fdatasync ||
             nr == TD_NR_fsync_range;
  return disk && fd >= 0 && fd <= 2;
}

static inline int td_kind_of(int nr) {
  if (nr == TD_NR_clock_gettime) return TD_KIND_CLOCK_GETTIME;
  if (nr == TD_NR_gettimeofday) return TD_KIND_GETTIMEOFDAY;
  if (nr == TD_NR_time) return TD_KIND_TIME;
  if (nr == TD_NR_getrandom) return TD_KIND_GETRANDOM;
  if (nr == TD_NR_nanosleep || nr == TD_NR_clock_nanosleep || nr == TD_NR_pause)
    return TD_KIND_SLEEP;
  if (td_is_sockio(nr)) return TD_KIND_SOCKIO;
  if (td_disk_op_matches(15, nr)) return TD_KIND_DISK;
  return TD_KIND_OTHER;
}

/* Virtual-clock dispatch: enabled flag plus syscall number -> action. */
static inline int td_vclock_action(int enabled, int nr) {
  if (!enabled) return TD_ACT_PASS;
  if (nr == TD_NR_clock_gettime) return TD_ACT_CLOCK;
  if (nr == TD_NR_gettimeofday) return TD_ACT_GTOD;
  if (nr == TD_NR_time) return TD_ACT_TIME;
  if (nr == TD_NR_getrandom) return TD_ACT_GETRANDOM;
  if (nr == TD_NR_nanosleep || nr == TD_NR_clock_nanosleep || nr == TD_NR_pause)
    return TD_ACT_SKIP;
  return TD_ACT_PASS;
}

static inline int td_netloss_fake_ret(int nr) {
  if (nr == TD_NR_sendto || nr == TD_NR_sendmsg) return 0; /* overridden by caller args; action still SKIP */
  return -11; /* -EAGAIN */
}

/* Total disk-fault decision: all guards in one pure predicate. */
static inline int td_disk_fires(int ops, int nr, long fd, int in_window,
                                int count_ok, int pct_ok) {
  if (!in_window || !count_ok || !pct_ok) return 0;
  if (td_is_stdio(nr, fd)) return 0;
  return td_disk_op_matches(ops, nr);
}

/* Total pass-through predicate: unknown syscalls are explicit PASS, never an
 * undocumented fallthrough. */
static inline int td_is_passthrough(int enabled, int nr) {
  return td_vclock_action(enabled, nr) == TD_ACT_PASS;
}
#endif

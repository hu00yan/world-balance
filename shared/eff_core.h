/* eff_core.h — pure decision logic of the A4 eBPF effect layer
 * (kernel/a4/src/detsim_eff.c), extracted so it can be refined by CBMC.
 *
 * The Lean model is formal/Clock.lean: the virtual-clock read is
 * `vclock seed n` = `VOp.tick n` applied to the epoch, the relative sleep is
 * `VOp.sleepRel`, the absolute sleep is `VOp.sleepAbs`, and the `time()` hook
 * is `vtime`.  The BPF programs in detsim_eff.c emit the same arithmetic
 * inline; this header is the reference decision function they implement and
 * the loader uses it to choose which hooks to attach from the mask.
 */
#ifndef DETSIM_EFF_CORE_H
#define DETSIM_EFF_CORE_H
#include <stdint.h>

/* mask bits (kernel/a4/src/detsim_eff.c usage line) */
#define EFF_MASK_CLOCK 1ULL  /* raw tracepoint rewrite: clock_gettime + gettimeofday */
#define EFF_MASK_RNG   2ULL  /* raw tracepoint rewrite: getrandom */
#define EFF_MASK_TIME  4ULL  /* fmod_ret on __x64_sys_time */
#define EFF_MASK_SLEEP 8ULL  /* fmod_ret skip nanosleep + advance virtual clock */
#define EFF_MASK_SKIP  16ULL /* negative knob: skip WITHOUT advancing */
#define EFF_MASK_CLKFAST 32ULL /* clock fast path: exit-only raw tp, pointer read from pt_regs (no sys_enter program) */
#define EFF_MASK_CLKFEXIT 64ULL /* clock fexit hooks: BTF fexit on the two syscalls, no raw tracepoint */

/* x86_64 syscall numbers hooked by the A4 route */
#define EFF_SYS_CLOCK_GETTIME   228ULL
#define EFF_SYS_GETTIMEOFDAY    96ULL
#define EFF_SYS_GETRANDOM       318ULL
#define EFF_SYS_NANOSLEEP       35ULL
#define EFF_SYS_CLOCK_NANOSLEEP 230ULL

#define EFF_EPOCH 1700000000ULL
#define EFF_EPOCH_NS 1700000000000000000ULL

/* ---- mask bit combinations ---- */
static inline int eff_mask_clock(uint64_t mask) { return (mask & EFF_MASK_CLOCK) != 0; }
static inline int eff_mask_rng(uint64_t mask)   { return (mask & EFF_MASK_RNG) != 0; }
static inline int eff_mask_time(uint64_t mask)  { return (mask & EFF_MASK_TIME) != 0; }
static inline int eff_mask_sleep(uint64_t mask) { return (mask & EFF_MASK_SLEEP) != 0; }
static inline int eff_mask_skip(uint64_t mask)  { return (mask & EFF_MASK_SKIP) != 0; }

/* sleep hooks are attached for bit 8 or bit 16; the tick map is created for
 * clock, sleep or skip */
static inline int eff_attach_sleep(uint64_t mask) {
    return (mask & (EFF_MASK_SLEEP | EFF_MASK_SKIP)) != 0;
}
static inline int eff_sleep_advances(uint64_t mask) {
    return (mask & EFF_MASK_SLEEP) != 0; /* bit 8 wins if both bits are set */
}
static inline int eff_need_tick_map(uint64_t mask) {
    return (mask & (EFF_MASK_CLOCK | EFF_MASK_SLEEP | EFF_MASK_SKIP | EFF_MASK_CLKFEXIT)) != 0;
}

/* ---- syscall dispatch decisions (raw tracepoint / fmod_ret) ---- */
static inline int eff_clock_syscall(uint64_t mask, uint64_t nr) {
    return eff_mask_clock(mask) &&
           (nr == EFF_SYS_CLOCK_GETTIME || nr == EFF_SYS_GETTIMEOFDAY);
}
static inline int eff_rand_syscall(uint64_t mask, uint64_t nr) {
    return eff_mask_rng(mask) && nr == EFF_SYS_GETRANDOM;
}
static inline int eff_time_hook(uint64_t mask) { return eff_mask_time(mask); }

/* ---- visible values (pre-increment tick n = seed*1e6 + counter) ---- */
/* clock_gettime: sec = 1700000000 + n/1000, nsec = (n % 1000) * 1e6.
 * `sec*1e9 + nsec == EFF_EPOCH_NS + n*1e6` == (VOp.tick n).apply epochNs. */
static inline void eff_clock_gettime(uint64_t n, uint64_t *sec, uint64_t *nsec) {
    *sec = EFF_EPOCH + n / 1000ULL;
    *nsec = (n % 1000ULL) * 1000000ULL;
}
/* gettimeofday: same clock as (sec, usec = nsec/1000) */
static inline void eff_gettimeofday(uint64_t n, uint64_t *sec, uint64_t *usec) {
    *sec = EFF_EPOCH + n / 1000ULL;
    *usec = (n % 1000ULL) * 1000ULL;
}
/* time() fmod_ret value: vtime seed n = epoch + (seed%1000)*1000 + n */
static inline uint64_t eff_time_value(uint64_t seed, uint64_t n) {
    return EFF_EPOCH + (seed % 1000ULL) * 1000ULL + n;
}
/* getrandom: SplitMix64 stream (see shared/rand_core if present) is handled
 * by the RNG component; the hook decision is just eff_rand_syscall. */

/* ---- sleep skip: ticks advanced (1 tick = 1 ms) ---- */
/* relative: delta = sec*1000 + ceil(nsec / 1e6) */
static inline uint64_t eff_sleep_delta(uint64_t sec, uint64_t nsec) {
    return sec * 1000ULL + (nsec + 999999ULL) / 1000000ULL;
}
/* absolute (TIMER_ABSTIME): deadline tick = (sec - epoch)*1000 + nsec/1e6 */
static inline uint64_t eff_sleep_abs_target(uint64_t sec, uint64_t nsec) {
    if (sec < EFF_EPOCH) return 0;
    return (sec - EFF_EPOCH) * 1000ULL + nsec / 1000000ULL;
}
/* tick after a skipped sleep:
 *   do_adv = 0 (mask bit 16 only): unchanged (skip without advance)
 *   relative: now + delta
 *   absolute: max(now, deadline)   [VOp.sleepAbs]
 */
static inline uint64_t eff_sleep_next(uint64_t now, int abstime, int do_adv,
                                      uint64_t sec, uint64_t nsec) {
    if (!do_adv) return now;
    if (abstime) {
        uint64_t dl = eff_sleep_abs_target(sec, nsec);
        return dl > now ? dl : now;
    }
    return now + eff_sleep_delta(sec, nsec);
}

/* sleep hook decision for a syscall: should it be overridden at all? */
static inline int eff_sleep_hook(uint64_t mask) { return eff_attach_sleep(mask); }

#endif

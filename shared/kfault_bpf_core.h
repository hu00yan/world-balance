/* kfault_bpf_core.h — shared BPF instruction emitters for the per-tid
 * window/count/pct decisions used by both x86_64 and arm64 fault engines.
 * These mirror shared/kfault_core.h; arch-specific syscall tables stay at
 * the call sites. */
#ifndef DETSIM_KFAULT_BPF_CORE_H
#define DETSIM_KFAULT_BPF_CORE_H

#define KF_BPF_WINDOW(p, f, S_SEQ, OFF_AT, OFF_UNTIL, L_NEXT, L_WOK) do { \
    ldx_dw(p, 9, 7, OFF_AT); \
    ldx_dw(p, 8, 10, S_SEQ); \
    fbr(&f, BPF_JMP|BPF_JGT|BPF_X, 9, 8, 0, L_NEXT); \
    ldx_dw(p, 2, 7, OFF_UNTIL); \
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, L_WOK); \
    fbr(&f, BPF_JMP|BPF_JLE|BPF_X, 2, 8, 0, L_NEXT); \
    flab(&f, L_WOK); \
} while (0)

#define KF_BPF_COUNT(p, f, OFF_COUNT, OFF_FIRED, L_NEXT, L_COK) do { \
    ldx_dw(p, 9, 7, OFF_COUNT); \
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 9, 0, 0, L_COK); \
    ldx_dw(p, 8, 7, OFF_FIRED); \
    fbr(&f, BPF_JMP|BPF_JLE|BPF_X, 9, 8, 0, L_NEXT); \
    flab(&f, L_COK); \
} while (0)

#define KF_BPF_PCT(p, f, seed, OFF_PCT, L_NEXT, L_POK) do { \
    ldx_dw(p, 8, 7, OFF_PCT); \
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_POK); \
    emit_roll(p, seed); \
    ldx_dw(p, 9, 7, OFF_PCT); \
    fbr(&f, BPF_JMP|BPF_JGE|BPF_X, 8, 9, 0, L_NEXT); \
    flab(&f, L_POK); \
} while (0)

#endif

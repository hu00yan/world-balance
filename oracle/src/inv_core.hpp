// inv_core.hpp — pure decision predicates of the invariant oracle.
//
// Each function returns 1 iff the corresponding invariant *fires* (is violated)
// for the given observations. They are the only branch decisions in inv.cpp and
// are proved equivalent to the Lean definitions in formal/Oracle.lean by
// formal/cbmc/inv_refinement.* (CBMC, all inputs) — see docs/oracle-invariants.md.
#pragma once
#include <stddef.h>
#include <stdint.h>

static inline int inv_fire_atomicity(uint32_t before, uint32_t after, int rc) {
    return rc < 0 && after != before;
}

static inline int inv_fire_durability(int rc, int disk_readable, uint32_t disk, uint32_t mem) {
    return rc >= 0 && disk_readable && disk != mem;
}

static inline int inv_fire_recovery_consistency(int rc, int disk_readable, uint32_t disk, uint32_t mem) {
    return rc >= 0 && disk_readable && disk != mem;
}

static inline int inv_fire_monotonicity(size_t before, size_t after, int rc,
                                        int compact, int recover) {
    int exempt = (rc >= 0) && (compact || recover);
    return after < before && !exempt;
}

static inline int inv_fire_idempotence(int second_ok, uint32_t s1, uint32_t s2,
                                       int source_readable_after) {
    return second_ok ? (s2 != s1) : source_readable_after;
}

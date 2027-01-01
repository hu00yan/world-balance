/* inv_refinement.cpp — CBMC refinement proof of oracle/src/inv.cpp against
 * the Lean invariant definitions in formal/Oracle.lean.
 *
 * For every nondeterministic observation/action combination, the actual
 * implementation's violation counters must equal the negated Lean predicate
 * (`Oracle.Atomicity` / `Durability` / `RecoveryConsistency` / `Monotonicity`
 * / `Idempotence`). See formal/OracleCore.lean for the Lean side of the bridge.
 *
 * Run: formal/cbmc/run.sh  (cbmc --function main inv_refinement.cpp)
 */
#include <stdint.h>
#include <stddef.h>

#include <cstdio>
#include <cstring>
/* newer CBMC flags libc calls with no body; stub setvbuf after the headers */
#define setvbuf(a, b, c, d) 0
#include "../../oracle/src/inv.cpp"

int nondet_int(void);
uint32_t nondet_uint32(void);
size_t nondet_size_t(void);
bool nondet_bool(void);

/* ---- mock workload observations (all nondeterministic sequences) ---- */
static uint32_t sig_seq[4];
static uint32_t dur_seq[4];
static size_t size_seq[3];
static int sig_i, dur_i, size_i;
static int rec_rc;

static uint32_t cb_sig(void *ctx) { (void)ctx; return sig_seq[sig_i++]; }
static uint32_t cb_dur(void *ctx) { (void)ctx; return dur_seq[dur_i++]; }
static size_t   cb_size(void *ctx) { (void)ctx; return size_seq[size_i++]; }
static int      cb_recover(void *ctx) { (void)ctx; return rec_rc; }

static void setup_env(void) {
    sig_i = dur_i = size_i = 0;
    inv_env e;
    e.ctx = 0;
    e.sig = cb_sig;
    e.durable_sig = cb_dur;
    e.size = cb_size;
    e.recover = cb_recover;
    inv_init(&e);
}

/* ---- specifications (negations of the Lean predicates in Oracle.lean) ---- */

/* Atomicity b a (.op rc _) :≡ rc < 0 → a.mem = b.mem */
static int spec_atomicity_fire(uint32_t before, uint32_t after, int rc) {
    return rc < 0 && after != before;
}

/* Durability a (.fsync rc) :≡ rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem */
static int spec_durability_fire(int rc, uint32_t disk, uint32_t mem) {
    int readable = (disk != INV_UNREADABLE);
    return rc >= 0 && readable && disk != mem;
}

/* RecoveryConsistency a (.recover rc) :≡ rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem */
static int spec_recovery_fire(int rc, uint32_t disk, uint32_t mem) {
    int readable = (disk != INV_UNREADABLE);
    return rc >= 0 && readable && disk != mem;
}

/* Monotonicity b a act, kind: 0 = .op rc compact, 1 = .recover rc, 2 = .fsync */
static int spec_monotonicity_fire(int kind, size_t before, size_t after, int rc, int compact) {
    int holds;
    if (kind == 0) holds = (rc >= 0 && compact) || after >= before;
    else if (kind == 1) holds = (rc >= 0) || after >= before;
    else holds = after >= before;
    return !holds;
}

/* Idempotence second sourceReadable a */
static int spec_idempotence_fire(int second_ok, uint32_t s1, uint32_t s2, int source_readable) {
    if (!second_ok) return source_readable;
    return s2 != s1;
}

int main(void) {
    /* ---------- atomicity + monotonicity on an operation ---------- */
    {
        uint32_t before = nondet_uint32();
        uint32_t after = nondet_uint32();
        size_t z0 = nondet_size_t();
        size_t z1 = nondet_size_t();
        int rc = nondet_int();
        int compact = nondet_bool();
        sig_seq[0] = before; sig_seq[1] = after; sig_seq[2] = after; sig_seq[3] = after;
        size_seq[0] = z0; size_seq[1] = z1; size_seq[2] = z1;
        setup_env();
        inv_op_begin("op", 0);
        inv_op_end(rc, compact ? INV_F_COMPACT : 0);
        __CPROVER_assert(inv_violations(INV_ATOMICITY) ==
                             (unsigned)spec_atomicity_fire(before, after, rc),
                         "atomicity fires iff !Atomicity (.op)");
        __CPROVER_assert(inv_violations(INV_MONOTONICITY) ==
                             (unsigned)spec_monotonicity_fire(0, z0, z1, rc, compact),
                         "monotonicity fires iff !Monotonicity (.op)");
    }

    /* ---------- monotonicity for .recover ---------- */
    {
        size_t z0 = nondet_size_t();
        size_t z1 = nondet_size_t();
        int rc = nondet_int();
        sig_seq[0] = 0; sig_seq[1] = 0; sig_seq[2] = 0; sig_seq[3] = 0;
        size_seq[0] = z0; size_seq[1] = z1; size_seq[2] = z1;
        setup_env();
        inv_op_begin("recover", 7);
        inv_op_end(rc, INV_F_RECOVER);
        __CPROVER_assert(inv_violations(INV_MONOTONICITY) ==
                             (unsigned)spec_monotonicity_fire(1, z0, z1, rc, 0),
                         "monotonicity fires iff !Monotonicity (.recover)");
    }

    /* ---------- monotonicity for .fsync ---------- */
    {
        size_t z0 = nondet_size_t();
        size_t z1 = nondet_size_t();
        int rc = nondet_int();
        sig_seq[0] = 0; sig_seq[1] = 0; sig_seq[2] = 0; sig_seq[3] = 0;
        size_seq[0] = z0; size_seq[1] = z1; size_seq[2] = z1;
        setup_env();
        inv_op_begin("fsync", 2);
        inv_op_end(rc, 0);
        __CPROVER_assert(inv_violations(INV_MONOTONICITY) ==
                             (unsigned)spec_monotonicity_fire(2, z0, z1, rc, 0),
                         "monotonicity fires iff !Monotonicity (.fsync)");
    }

    /* ---------- durability ---------- */
    {
        int rc = nondet_int();
        uint32_t disk = nondet_uint32();
        uint32_t mem = nondet_uint32();
        dur_seq[0] = disk; dur_seq[1] = disk; dur_seq[2] = disk; dur_seq[3] = disk;
        sig_seq[0] = mem;  sig_seq[1] = mem;  sig_seq[2] = mem;  sig_seq[3] = mem;
        setup_env();
        inv_fsync_done(rc);
        __CPROVER_assert(inv_violations(INV_DURABILITY) ==
                             (unsigned)spec_durability_fire(rc, disk, mem),
                         "durability fires iff !Durability (.fsync)");
    }

    /* ---------- recovery consistency + idempotence ---------- */
    {
        int rc = nondet_int();
        uint32_t disk = nondet_uint32();
        uint32_t mem = nondet_uint32();
        uint32_t s1 = nondet_uint32();
        uint32_t s2 = nondet_uint32();
        uint32_t avail = nondet_uint32();
        int r2 = nondet_int();
        __CPROVER_assume(rc >= 0);  /* inv_recover_done returns early on rc < 0 */
        dur_seq[0] = disk; dur_seq[1] = avail; dur_seq[2] = avail; dur_seq[3] = avail;
        if (disk != INV_UNREADABLE) {
            sig_seq[0] = mem; sig_seq[1] = s1; sig_seq[2] = s2; sig_seq[3] = s2;
        } else {
            sig_seq[0] = s1;  sig_seq[1] = s2; sig_seq[2] = s2; sig_seq[3] = s2;
        }
        rec_rc = r2;
        setup_env();
        inv_recover_done(rc);
        __CPROVER_assert(inv_violations(INV_RECOVERY) ==
                             (unsigned)spec_recovery_fire(rc, disk, mem),
                         "recovery_consistency fires iff !RecoveryConsistency (.recover)");
        __CPROVER_assert(inv_violations(INV_IDEMPOTENCE) ==
                             (unsigned)spec_idempotence_fire(r2 >= 0, s1, s2,
                                                             avail != INV_UNREADABLE),
                         "idempotence fires iff !Idempotence");
    }

    return 0;
}

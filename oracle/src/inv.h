/* inv.h — reusable invariant oracle library for detsim workloads (FTLC-built).
 *
 * Five invariants, checked through workload callbacks:
 *   atomicity             a failed op (rc < 0) must not change committed state
 *   durability            after a successful fsync, replay(durable log) == committed state
 *   recovery_consistency  after a successful recover, replay(durable log) == committed state
 *   monotonicity          a monotone size (journal length) never shrinks except on a
 *                         successful compact/recover
 *   idempotence           running recovery a second time leaves committed state unchanged
 *
 * A workload includes this header, fills an inv_env with its callbacks, calls
 * inv_init(), wraps every op in inv_op_begin()/inv_op_end(), and calls
 * inv_fsync_done()/inv_recover_done() at the right points. inv_summary() prints
 * one INVSTAT line: number of checks and number of violations per invariant.
 *
 * durable_sig() must return 0xdeadbeef (INV_UNREADABLE) when the durable source
 * cannot be read (e.g. injected I/O fault); that check is then skipped, not
 * reported as a violation.
 */
#ifndef INV_H
#define INV_H
#include <stddef.h>
#include <stdint.h>

enum {
    INV_ATOMICITY = 0,
    INV_DURABILITY = 1,
    INV_RECOVERY = 2,
    INV_MONOTONICITY = 3,
    INV_IDEMPOTENCE = 4,
    INV_KINDS = 5
};

#define INV_UNREADABLE 0xdeadbeefu

enum {
    INV_F_COMPACT = 1, /* successful op may shrink the monotone size */
    INV_F_RECOVER = 2  /* successful recover may shrink the monotone size */
};

typedef struct inv_env {
    void *ctx;
    uint32_t (*sig)(void *ctx);          /* committed in-memory state signature */
    uint32_t (*durable_sig)(void *ctx);  /* replay durable log -> state sig, or INV_UNREADABLE */
    size_t   (*size)(void *ctx);         /* monotone size (journal length) */
    int      (*recover)(void *ctx);      /* run recovery procedure; rc < 0 = failed */
} inv_env;

void inv_init(const inv_env *env);
void inv_op_begin(const char *op, int type);
void inv_op_end(int rc, unsigned flags);
void inv_fsync_done(int rc);
void inv_recover_done(int rc);
void inv_summary(void);
unsigned long inv_checks(int kind);
unsigned long inv_violations(int kind);
#endif

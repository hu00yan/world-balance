/* inv.c — implementation of the reusable invariant oracle library. */
#include "inv.h"
#include <stdio.h>

static inv_env env;
static int ready;
static unsigned long checks[INV_KINDS];
static unsigned long viols[INV_KINDS];

static const char *names[INV_KINDS] = {
    "atomicity", "durability", "recovery_consistency", "monotonicity", "idempotence"
};

typedef struct {
    int active;
    const char *op;
    int type;
    uint32_t sig;
    size_t size;
} op_snap;

static op_snap cur;

void inv_init(const inv_env *e) {
    env = *e;
    ready = 1;
    for (int i = 0; i < INV_KINDS; i++) { checks[i] = 0; viols[i] = 0; }
    setvbuf(stdout, NULL, _IOLBF, 0);
}

void inv_op_begin(const char *op, int type) {
    if (!ready) return;
    cur.active = 1;
    cur.op = op;
    cur.type = type;
    cur.sig = env.sig(env.ctx);
    cur.size = env.size(env.ctx);
}

void inv_op_end(int rc, unsigned flags) {
    if (!ready || !cur.active) return;
    cur.active = 0;

    if (rc < 0) {
        checks[INV_ATOMICITY]++;
        uint32_t after = env.sig(env.ctx);
        if (after != cur.sig) {
            viols[INV_ATOMICITY]++;
            printf("INVARIANT atomicity op=%s type=%d before=%08x after=%08x\n",
                   cur.op, cur.type, cur.sig, after);
        }
    }

    checks[INV_MONOTONICITY]++;
    size_t now = env.size(env.ctx);
    int exempt = (rc >= 0) && ((flags & INV_F_COMPACT) || (flags & INV_F_RECOVER));
    if (now < cur.size && !exempt) {
        viols[INV_MONOTONICITY]++;
        printf("INVARIANT monotonicity op=%s type=%d size=%zu->%zu\n",
               cur.op, cur.type, cur.size, now);
    }
}

void inv_fsync_done(int rc) {
    if (!ready || rc < 0) return;
    checks[INV_DURABILITY]++;
    uint32_t disk = env.durable_sig(env.ctx);
    if (disk == INV_UNREADABLE) return;
    uint32_t mem = env.sig(env.ctx);
    if (disk != mem) {
        viols[INV_DURABILITY]++;
        printf("INVARIANT durability op=%s type=%d disk=%08x mem=%08x\n",
               cur.op ? cur.op : "?", cur.type, disk, mem);
    }
}

void inv_recover_done(int rc) {
    if (!ready || rc < 0) return;

    checks[INV_RECOVERY]++;
    uint32_t disk = env.durable_sig(env.ctx);
    if (disk != INV_UNREADABLE) {
        uint32_t mem = env.sig(env.ctx);
        if (disk != mem) {
            viols[INV_RECOVERY]++;
            printf("INVARIANT recovery_consistency op=%s type=%d disk=%08x mem=%08x\n",
                   cur.op ? cur.op : "?", cur.type, disk, mem);
        }
    }

    checks[INV_IDEMPOTENCE]++;
    uint32_t s1 = env.sig(env.ctx);
    int r2 = env.recover(env.ctx);
    uint32_t s2 = env.sig(env.ctx);
    int fire = 0;
    if (r2 < 0) {
        /* a retry that fails only because the durable source became unreadable
         * (injected I/O fault) is not an idempotence signal */
        uint32_t avail = env.durable_sig(env.ctx);
        fire = (avail != INV_UNREADABLE);
    } else {
        fire = (s2 != s1);
    }
    if (fire) {
        viols[INV_IDEMPOTENCE]++;
        printf("INVARIANT idempotence op=%s rc2=%d before=%08x after=%08x\n",
               cur.op ? cur.op : "?", r2, s1, s2);
    }
}

void inv_summary(void) {
    if (!ready) return;
    printf("INVSTAT checks");
    for (int i = 0; i < INV_KINDS; i++) printf(" %s=%lu", names[i], checks[i]);
    printf(" fires");
    for (int i = 0; i < INV_KINDS; i++) printf(" %s=%lu", names[i], viols[i]);
    printf("\n");
}

unsigned long inv_checks(int kind) { return (kind >= 0 && kind < INV_KINDS) ? checks[kind] : 0; }
unsigned long inv_violations(int kind) { return (kind >= 0 && kind < INV_KINDS) ? viols[kind] : 0; }

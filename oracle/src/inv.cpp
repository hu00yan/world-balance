// inv.cpp — implementation of the reusable invariant oracle library (C++).
#include "inv.hpp"
#include "inv_core.hpp"

#include <cstdio>
#include <cstring>

static inv_env env;
static int ready;
static unsigned long checks[INV_KINDS];
static unsigned long viols[INV_KINDS];

static const char* names[INV_KINDS] = {
    "atomicity", "durability", "recovery_consistency", "monotonicity", "idempotence"
};

struct op_snap {
    int active = 0;
    const char* op = nullptr;
    int type = 0;
    uint32_t sig = 0;
    size_t size = 0;
};

static op_snap cur;

#define INV_MAX_CUSTOM 16
struct inv_custom {
    const char* name;
    inv_check_fn fn;
    void* ctx;
    unsigned long checks;
    unsigned long fires;
};
static inv_custom customs[INV_MAX_CUSTOM];
static int ncustom;

void inv_init(const inv_env* e) {
    env = *e;
    ready = 1;
    for (int i = 0; i < INV_KINDS; i++) {
        checks[i] = 0;
        viols[i] = 0;
    }
    ncustom = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
}

void inv_register(const char* name, inv_check_fn fn, void* ctx) {
    if (!name || !*name) return;
    if (ncustom >= INV_MAX_CUSTOM) return;
    customs[ncustom].name = name;
    customs[ncustom].fn = fn;
    customs[ncustom].ctx = ctx;
    customs[ncustom].checks = 0;
    customs[ncustom].fires = 0;
    ncustom++;
}

void inv_report(const char* name, int ok, const char* detail) {
    if (!name) return;
    for (int i = 0; i < ncustom; i++) {
        if (std::strcmp(customs[i].name, name) == 0) {
            customs[i].checks++;
            if (!ok) {
                customs[i].fires++;
                printf("INVARIANT %s %s\n", name, detail ? detail : "");
            }
            return;
        }
    }
}

void inv_run_custom(void) {
    for (int i = 0; i < ncustom; i++)
        if (customs[i].fn) customs[i].fn(customs[i].ctx);
}

void inv_op_begin(const char* op, int type) {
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
        if (inv_fire_atomicity(cur.sig, after, rc)) {
            viols[INV_ATOMICITY]++;
            printf("INVARIANT atomicity op=%s type=%d before=%08x after=%08x\n",
                   cur.op, cur.type, cur.sig, after);
        }
    }

    checks[INV_MONOTONICITY]++;
    size_t now = env.size(env.ctx);
    if (inv_fire_monotonicity(cur.size, now, rc,
                              (flags & INV_F_COMPACT) != 0,
                              (flags & INV_F_RECOVER) != 0)) {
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
    if (inv_fire_durability(rc, 1, disk, mem)) {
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
        if (inv_fire_recovery_consistency(rc, 1, disk, mem)) {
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
        uint32_t avail = env.durable_sig(env.ctx);
        fire = inv_fire_idempotence(0, s1, s2, avail != INV_UNREADABLE);
    } else {
        fire = inv_fire_idempotence(1, s1, s2, 0);
    }
    if (fire) {
        viols[INV_IDEMPOTENCE]++;
        printf("INVARIANT idempotence op=%s rc2=%d before=%08x after=%08x\n",
               cur.op ? cur.op : "?", r2, s1, s2);
    }
}

void inv_summary(void) {
    if (!ready) return;
    inv_run_custom();
    printf("INVSTAT checks");
    for (int i = 0; i < INV_KINDS; i++) printf(" %s=%lu", names[i], checks[i]);
    for (int i = 0; i < ncustom; i++) printf(" %s=%lu", customs[i].name, customs[i].checks);
    printf(" fires");
    for (int i = 0; i < INV_KINDS; i++) printf(" %s=%lu", names[i], viols[i]);
    for (int i = 0; i < ncustom; i++) printf(" %s=%lu", customs[i].name, customs[i].fires);
    printf("\n");
}

unsigned long inv_checks(int kind) { return (kind >= 0 && kind < INV_KINDS) ? checks[kind] : 0; }
unsigned long inv_violations(int kind) { return (kind >= 0 && kind < INV_KINDS) ? viols[kind] : 0; }

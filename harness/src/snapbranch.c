/* snapbranch — checkpoint / branch / compare for an unmodified binary.
 *
 * The deterministic configuration (virtual clock + seeded RNG + ASLR off) makes
 * the prefix up to `--at N` replayable, so "restoring a snapshot at event N" is
 * a replay to N; both branches then continue from that identical state.
 *
 * Checks performed (all must pass):
 *   1. replay determinism: baseline and branch-A prefixes [1..N-1] are identical
 *   2. restored continuation: branch-A suffix [N..] equals the uninterrupted path
 *   3. fault branch (if --branch-fault given) diverges from baseline at/after N
 *   4. fault branch is reproducible (two runs, identical traces)
 *
 * usage:
 *   snapbranch --at N [--branch-fault SPEC] [--seed S] [--seedfile PLAN] [--keep DIR] -- cmd...
 * SPEC: net-loss:PCT | disk-errno:NAME[:OPS] | clock-jump:MS
 * --seedfile loads a detsim-seed v1 plan for the baseline; the branch adds the
 * --branch-fault event at the checkpoint on top of that plan.
 */
#include "detsim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    char **lines;
    size_t n;
    unsigned long long hash;
    int exit_code;
} tr_t;

static int tr_load(const char *path, tr_t *t) {
    memset(t, 0, sizeof(*t));
    t->exit_code = -999;
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char buf[1024];
    size_t cap = 0;
    while (fgets(buf, sizeof buf, f)) {
        size_t l = strlen(buf);
        while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
        if (buf[0] == '#') {
            char *h = strstr(buf, "hash=");
            if (h) sscanf(h, "hash=%llx", &t->hash);
            char *x = strstr(buf, "exit=");
            if (x) sscanf(x, "exit=%d", &t->exit_code);
            continue;
        }
        if (!buf[0]) continue;
        if (t->n == cap) { cap = cap ? cap * 2 : 256; t->lines = (char **)realloc(t->lines, cap * sizeof(char *)); }
        t->lines[t->n++] = strdup(buf);
    }
    fclose(f);
    return 0;
}

static int line_eq(const char *a, const char *b) { return strcmp(a, b) == 0; }

static int prefix_equal(tr_t *a, tr_t *b, size_t n) {
    if (a->n < n || b->n < n) return 0;
    for (size_t i = 0; i < n; i++) if (!line_eq(a->lines[i], b->lines[i])) return 0;
    return 1;
}
static int suffix_equal(tr_t *a, tr_t *b, size_t from) {
    size_t na = a->n - from, nb = b->n - from;
    if (na != nb) return 0;
    for (size_t i = 0; i < na; i++) if (!line_eq(a->lines[from + i], b->lines[from + i])) return 0;
    return 1;
}
static size_t suffix_diff_count(tr_t *a, tr_t *b, size_t from, size_t *first) {
    size_t n = a->n < b->n ? a->n : b->n;
    size_t cnt = 0; int seen = 0;
    for (size_t i = from; i < n; i++) {
        if (!line_eq(a->lines[i], b->lines[i])) {
            if (!seen) { seen = 1; if (first) *first = i; }
            cnt++;
        }
    }
    if (a->n != b->n) cnt += (a->n > b->n ? a->n : b->n) - n;
    return cnt;
}

int main(int argc, char **argv) {
    long at = 0;
    const char *fault = NULL;
    const char *keep = NULL;
    const char *seedfile = NULL;
    unsigned long long seed = 1;
    int seed_given = 0;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { i++; break; }
        if (!strcmp(a, "--at") && i + 1 < argc) at = atol(argv[++i]);
        else if (!strcmp(a, "--branch-fault") && i + 1 < argc) fault = argv[++i];
        else if (!strcmp(a, "--seed") && i + 1 < argc) { seed = strtoull(argv[++i], NULL, 0); seed_given = 1; }
        else if (!strcmp(a, "--seedfile") && i + 1 < argc) seedfile = argv[++i];
        else if (!strcmp(a, "--keep") && i + 1 < argc) keep = argv[++i];
        else { fprintf(stderr, "usage: snapbranch --at N [--branch-fault SPEC] [--seed S] [--seedfile PLAN] [--keep DIR] -- cmd...\n"); return 2; }
    }
    if (i >= argc || at <= 0) { fprintf(stderr, "snapbranch: need --at N (>0) and a command\n"); return 2; }

    char dir[512];
    if (keep) { snprintf(dir, sizeof dir, "%s", keep); mkdir(dir, 0755); }
    else { snprintf(dir, sizeof dir, "/tmp/snapbranch.XXXXXX"); if (!mkdtemp(dir)) { perror("mkdtemp"); return 1; } }

    char t_base[600], t_a[600], t_b1[600], t_b2[600];
    snprintf(t_base, sizeof t_base, "%s/baseline.trace", dir);
    snprintf(t_a, sizeof t_a, "%s/branchA.trace", dir);
    snprintf(t_b1, sizeof t_b1, "%s/branchB.trace", dir);
    snprintf(t_b2, sizeof t_b2, "%s/branchB2.trace", dir);

    ds_cfg base;
    ds_cfg_init(&base);
    ds_plan_ev plan[DS_MAX_PLAN];
    int plan_n = 0;
    memset(plan, 0, sizeof plan);
    if (seedfile) {
        unsigned long long pseed = 0, phash = 0;
        if (ds_plan_load_file(seedfile, plan, DS_MAX_PLAN, &plan_n, &pseed, &phash) != 0) {
            fprintf(stderr, "snapbranch: cannot read seed file %s\n", seedfile);
            return 2;
        }
        if (!seed_given && pseed) seed = pseed;
    }
    base.seed = seed;
    base.plan = plan;
    base.plan_n = plan_n;
    base.plan_hash = ds_plan_hash(plan, plan_n, seed);

    ds_result res;
    base.trace_path = t_base;
    if (ds_trace_run(&argv[i], &base, &res) != 0) return 1;
    int base_exit = res.exit_code;

    ds_cfg ca = base;
    ca.trace_path = t_a;
    if (ds_trace_run(&argv[i], &ca, &res) != 0) return 1;
    int a_exit = res.exit_code;

    ds_cfg cb = base;
    cb.trace_path = t_b1;
    ds_plan_ev bp[DS_MAX_PLAN];
    memcpy(bp, plan, sizeof bp);
    int bp_n = plan_n;
    if (fault) {
        if (bp_n >= DS_MAX_PLAN) { fprintf(stderr, "snapbranch: seed plan full\n"); return 2; }
        ds_plan_ev *e = &bp[bp_n++];
        memset(e, 0, sizeof *e);
        e->at = at;
        if (!strncmp(fault, "net-loss:", 9)) {
            e->kind = DS_PEV_NET_LOSS;
            e->pct = atoi(fault + 9);
        } else if (!strncmp(fault, "disk-errno:", 11)) {
            char spec[64];
            snprintf(spec, sizeof spec, "%s", fault + 11);
            char *ops = strchr(spec, ':');
            e->kind = DS_PEV_DISK_ERRNO;
            e->ops = 15;
            if (ops) { *ops = 0; e->ops = atoi(ops + 1); }
            e->err = ds_str_to_errno(spec);
        } else if (!strncmp(fault, "clock-jump:", 11)) {
            e->kind = DS_PEV_CLOCK_JUMP;
            e->ms = atol(fault + 11);
        } else {
            fprintf(stderr, "snapbranch: unknown fault spec '%s'\n", fault);
            return 2;
        }
        for (int k = 0; k < bp_n; k++) { bp[k].fired = 0; bp[k].fired_at = 0; }
        cb.plan = bp;
        cb.plan_n = bp_n;
        cb.plan_hash = ds_plan_hash(bp, bp_n, seed);
    }
    if (ds_trace_run(&argv[i], &cb, &res) != 0) return 1;

    ds_cfg cb2 = cb;
    cb2.trace_path = t_b2;
    if (ds_trace_run(&argv[i], &cb2, &res) != 0) return 1;

    tr_t B0, A, B1, B2;
    if (tr_load(t_base, &B0) || tr_load(t_a, &A) || tr_load(t_b1, &B1) || tr_load(t_b2, &B2)) {
        fprintf(stderr, "snapbranch: failed to load traces\n"); return 1;
    }
    if ((size_t)at > B0.n) {
        fprintf(stderr, "snapbranch: checkpoint %ld beyond run length %zu\n", at, B0.n);
        return 1;
    }
    size_t idx = (size_t)at - 1;

    int pass = 1;
    int c1 = prefix_equal(&B0, &A, idx);
    printf("%s 1. replay-prefix  : events 1..%ld identical (baseline vs branch A)\n", c1 ? "PASS" : "FAIL", at - 1);
    if (!c1) pass = 0;

    int c2 = suffix_equal(&B0, &A, idx) && base_exit == a_exit;
    printf("%s 2. restored-branch: events %ld..%zu identical to uninterrupted path (exit %d vs %d)\n",
           c2 ? "PASS" : "FAIL", at, B0.n, base_exit, a_exit);
    if (!c2) pass = 0;

    if (fault) {
        size_t first = 0;
        size_t nd = suffix_diff_count(&B0, &B1, idx, &first);
        int c3 = nd > 0;
        printf("%s 3. fault-branch   : %zu events differ from baseline after checkpoint (%s:%s)\n",
               c3 ? "PASS" : "FAIL", nd, fault, c3 ? "fault took effect" : "fault had no effect");
        if (c3) printf("     first divergence at event %zu:\n     base: %s\n     B   : %s\n", first + 1, B0.lines[first], B1.lines[first]);
        if (!c3) pass = 0;
        int c4 = suffix_equal(&B1, &B2, idx) && B1.hash == B2.hash;
        printf("%s 4. reproducibility : branch B run twice identical (hash %016llx)\n", c4 ? "PASS" : "FAIL", B1.hash);
        if (!c4) pass = 0;
    }
    printf("%s snapbranch at=%ld dir=%s events=%zu (baseline hash %016llx)\n",
           pass ? "OK" : "FAILED", at, dir, B0.n, B0.hash);
    return pass ? 0 : 1;
}

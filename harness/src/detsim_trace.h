/* detsim_trace.h — in-process trace recorder for lane A (deterministic simulator
 * built into the program). Produces exactly the same trace format as
 * tracesample so `tracediff` compares both lanes with one tool.
 *
 *   dt_trace *t = dt_open("run.trace", seed);
 *   dt_rand(t, "sim.schedule", &rst);        // deterministic RNG + logged decision
 *   dt_event(t, "net.send", "len=%d dst=%s", n, "peer1");
 *   dt_close(t);
 */
#ifndef DETSIM_TRACE_H
#define DETSIM_TRACE_H

#include <stddef.h>
#include <stdio.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
    char op[40];
    long at;
    long err, ops, count, ms, pct;
    long until, signal;
    int actor;
    char value[64];
    char path[96];
    int used;
} dt_sev;

typedef struct {
    dt_sev ev[128];
    int n;
    unsigned long long seed;
    unsigned long long hash;
    int loaded;
} dt_seed;

typedef struct dt_trace {
    FILE *f;
    unsigned long long hash;
    unsigned long long events;
    unsigned long long seed;
    unsigned long long rng;
    unsigned long long plan_hash;
    dt_seed *seedp;
} dt_trace;

static unsigned long long dt_fnv(unsigned long long h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ULL; }
    return h;
}

static long dt_sev_num(const char *v) {
    return strtol(v, NULL, 0);
}

static long dt_sev_errno(const char *v) {
    struct { const char *n; long x; } tab[] = {
        {"EPERM", 1}, {"ENOENT", 2}, {"EIO", 5}, {"EBADF", 9}, {"EAGAIN", 11},
        {"ENOMEM", 12}, {"EBUSY", 16}, {"ENODEV", 19}, {"ENOSPC", 28},
        {"EROFS", 30}, {"EPIPE", 32}, {"ENOTEMPTY", 39}, {"ECONNRESET", 104},
        {"ETIMEDOUT", 110}, {"EINTR", 4}, {"EINVAL", 22}, {"EDQUOT", 122},
    };
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++)
        if (!strcmp(tab[i].n, v)) return tab[i].x;
    return strtol(v, NULL, 0);
}

static long dt_sev_ops(const char *v) {
    char *end = NULL;
    long x = strtol(v, &end, 0);
    if (end && end != v && *end == 0) return x;
    long m = 0;
    char buf[64];
    snprintf(buf, sizeof buf, "%s", v);
    char *p = buf;
    while (p && *p) {
        char *c = strchr(p, ',');
        if (c) *c = 0;
        if (!strcmp(p, "write")) m |= 1;
        else if (!strcmp(p, "fsync")) m |= 2;
        else if (!strcmp(p, "open")) m |= 4;
        else if (!strcmp(p, "read")) m |= 8;
        else if (*p) m |= dt_sev_num(p);
        p = c ? c + 1 : NULL;
    }
    return m ? m : 15;
}

/* canonical event line — must match ds_plan_canonical_line in detsim_ptrace.c */
static void dt_sev_line(const dt_sev *e, char *b, size_t cap) {
    int n;
    if (!strcmp(e->op, "clock.jump")) {
        n = snprintf(b, cap, "clock.jump at=%ld ms=%ld", e->at, e->ms);
        if (e->until > 0) snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
    } else if (!strcmp(e->op, "disk.errno")) {
        n = snprintf(b, cap, "disk.errno at=%ld count=%ld errno=%ld ops=%ld", e->at, e->count, e->err, e->ops);
        if (e->path[0]) n += snprintf(b + n, cap - (size_t)n, " path=%s", e->path);
        if (e->pct > 0) n += snprintf(b + n, cap - (size_t)n, " pct=%ld", e->pct);
        if (e->until > 0) snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
    } else if (!strcmp(e->op, "net.loss")) {
        n = snprintf(b, cap, "net.loss at=%ld pct=%ld", e->at, e->pct);
        if (e->until > 0) snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
    } else if (!strcmp(e->op, "net.delay")) {
        n = snprintf(b, cap, "net.delay at=%ld ms=%ld", e->at, e->ms);
        if (e->until > 0) snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
    } else if (!strcmp(e->op, "sched.pick")) snprintf(b, cap, "sched.pick actor=%d at=%ld", e->actor, e->at);
    else if (!strcmp(e->op, "proc.kill")) snprintf(b, cap, "proc.kill at=%ld actor=%d count=%ld signal=%ld", e->at, e->actor, e->count, e->signal ? e->signal : 9);
    else if (!strcmp(e->op, "proc.pause")) {
        n = snprintf(b, cap, "proc.pause at=%ld actor=%d", e->at, e->actor);
        if (e->until > 0) snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
    }
    else snprintf(b, cap, "%s at=%ld value=%s", e->op, e->at, e->value);
}

static unsigned long long dt_seed_hash(const dt_seed *sd) {
    static char lines[128][320];
    int ord[128];
    int n = sd->n;
    for (int i = 0; i < n; i++) { dt_sev_line(&sd->ev[i], lines[i], sizeof lines[i]); ord[i] = i; }
    for (int i = 1; i < n; i++) {
        int k = ord[i], j = i - 1;
        while (j >= 0) {
            int a = ord[j], b = k;
            int c = sd->ev[a].at != sd->ev[b].at ? (sd->ev[a].at < sd->ev[b].at ? -1 : 1)
                                                 : strcmp(lines[a], lines[b]);
            if (c <= 0) break;
            ord[j + 1] = ord[j]; j--;
        }
        ord[j + 1] = k;
    }
    unsigned long long h = 0xcbf29ce484222325ULL;
    char hdr[48];
    int hl = snprintf(hdr, sizeof hdr, "seed=%llu\n", sd->seed);
    h = dt_fnv(h, hdr, (size_t)hl);
    for (int i = 0; i < n; i++) {
        const char *l = lines[ord[i]];
        h = dt_fnv(h, l, strlen(l));
        h = dt_fnv(h, "\n", 1);
    }
    return h;
}

/* Tokens each event op may carry (same rule as ds_plan_load_file): an unknown token or
 * an unknown op rejects the whole seed instead of injecting the wrong thing. */
static int dt_seed_token_ok(const char *op, const char *k) {
    if (!strncmp(op, "effect.", 7)) return !strcmp(k, "at") || !strcmp(k, "value");
    if (!strcmp(op, "clock.jump")) return !strcmp(k, "at") || !strcmp(k, "ms") || !strcmp(k, "until");
    if (!strcmp(op, "disk.errno")) return !strcmp(k, "at") || !strcmp(k, "errno") ||
                                          !strcmp(k, "ops") || !strcmp(k, "count") ||
                                          !strcmp(k, "pct") || !strcmp(k, "path") || !strcmp(k, "until");
    if (!strcmp(op, "net.loss")) return !strcmp(k, "at") || !strcmp(k, "pct") || !strcmp(k, "until");
    if (!strcmp(op, "net.delay")) return !strcmp(k, "at") || !strcmp(k, "ms") || !strcmp(k, "until");
    if (!strcmp(op, "sched.pick")) return !strcmp(k, "at") || !strcmp(k, "actor");
    if (!strcmp(op, "proc.kill")) return !strcmp(k, "at") || !strcmp(k, "actor") ||
                                        !strcmp(k, "count") || !strcmp(k, "signal") ||
                                        !strcmp(k, "until");
    if (!strcmp(op, "proc.pause")) return !strcmp(k, "at") || !strcmp(k, "actor") ||
                                         !strcmp(k, "until");
    return 0;
}

static int dt_seed_op_known(const char *op) {
    if (!strncmp(op, "effect.", 7)) return 1;
    return !strcmp(op, "clock.jump") || !strcmp(op, "disk.errno") || !strcmp(op, "net.loss") ||
           !strcmp(op, "net.delay") || !strcmp(op, "sched.pick") ||
           !strcmp(op, "proc.kill") || !strcmp(op, "proc.pause");
}

/* Parse a detsim-seed v1 file (same grammar as the tracer's ds_plan_load_file). */
static int dt_seed_load(const char *path, dt_seed *sd) {
    memset(sd, 0, sizeof(*sd));
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    int seed_set = 0;
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l-1] == '\n' || line[l-1] == '\r' || line[l-1] == ' ' || line[l-1] == '\t')) line[--l] = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) continue;
        if (*p == '#') {
            char *s2 = strstr(p, "seed=");
            if (s2 && !seed_set) { sd->seed = strtoull(s2 + 5, NULL, 0); seed_set = 1; }
            continue;
        }
        char *tok[16];
        int nt = 0;
        char *q = p;
        while (*q && nt < 16) {
            while (*q == ' ' || *q == '\t') q++;
            if (!*q) break;
            tok[nt++] = q;
            while (*q && *q != ' ' && *q != '\t') q++;
            if (*q) *q++ = 0;
        }
        if (!nt) continue;
        if (!strcmp(tok[0], "seed")) {
            if (nt > 1) { sd->seed = strtoull(tok[1], NULL, 0); seed_set = 1; }
            continue;
        }
        if (sd->n >= 128) continue;
        if (!dt_seed_op_known(tok[0])) {
            fprintf(stderr, "detsim: %s: unknown event op '%s' (seed not loaded)\n", path, tok[0]);
            fclose(f);
            return -2;
        }
        dt_sev *e = &sd->ev[sd->n];
        memset(e, 0, sizeof *e);
        snprintf(e->op, sizeof e->op, "%s", tok[0]);
        e->at = 1;
        e->ops = 15;
        int has_at = 0;
        for (int i = 1; i < nt; i++) {
            char *eq = strchr(tok[i], '=');
            if (!eq) {
                if (!strncmp(e->op, "effect.", 7)) snprintf(e->value, sizeof e->value, "%s", tok[i]);
                else {
                    fprintf(stderr, "detsim: %s: token '%s' is not key=value on '%s' (seed not loaded)\n",
                            path, tok[i], tok[0]);
                    fclose(f);
                    return -2;
                }
                continue;
            }
            *eq = 0;
            const char *k = tok[i], *v = eq + 1;
            if (!dt_seed_token_ok(e->op, k)) {
                fprintf(stderr, "detsim: %s: unknown token '%s' for event '%s' (seed not loaded)\n",
                        path, k, tok[0]);
                fclose(f);
                return -2;
            }
            if (!strcmp(k, "at")) { e->at = dt_sev_num(v); has_at = 1; }
            else if (!strcmp(k, "ms")) e->ms = dt_sev_num(v);
            else if (!strcmp(k, "pct")) e->pct = dt_sev_num(v);
            else if (!strcmp(k, "errno")) e->err = dt_sev_errno(v);
            else if (!strcmp(k, "ops")) e->ops = dt_sev_ops(v);
            else if (!strcmp(k, "count")) e->count = dt_sev_num(v);
            else if (!strcmp(k, "actor")) e->actor = atoi(v);
            else if (!strcmp(k, "until")) e->until = dt_sev_num(v);
            else if (!strcmp(k, "signal")) {
                struct { const char *n; long x; } tab[] = {
                    {"SIGHUP", 1}, {"SIGINT", 2}, {"SIGQUIT", 3}, {"SIGABRT", 6}, {"SIGKILL", 9},
                    {"SIGUSR1", 10}, {"SIGSEGV", 11}, {"SIGUSR2", 12}, {"SIGPIPE", 13}, {"SIGTERM", 15},
                };
                e->signal = dt_sev_num(v);
                for (size_t ti = 0; ti < sizeof tab / sizeof tab[0]; ti++)
                    if (!strcmp(tab[ti].n, v)) { e->signal = tab[ti].x; break; }
            }
            else if (!strcmp(k, "path")) snprintf(e->path, sizeof e->path, "%s", v);
            else if (!strcmp(k, "value")) snprintf(e->value, sizeof e->value, "%s", v);
        }
        if (!has_at && !strncmp(e->op, "effect.", 7)) e->at = 0;
        sd->n++;
    }
    fclose(f);
    sd->hash = dt_seed_hash(sd);
    sd->loaded = 1;
    return 0;
}

static dt_trace *dt_open(const char *path, unsigned long long seed) {
    dt_trace *t = (dt_trace *)calloc(1, sizeof(dt_trace));
    t->hash = 0xcbf29ce484222325ULL;
    t->seed = seed;
    t->rng = seed ? seed : 0x9e3779b97f4a7c15ULL;
    dt_seed *sd = (dt_seed *)calloc(1, sizeof(dt_seed));
    sd->seed = seed;
    sd->hash = dt_seed_hash(sd);
    t->plan_hash = sd->hash;
    free(sd);
    t->f = fopen(path, "w");
    if (t->f) fprintf(t->f, "# detsim-trace v1 seed=%llu plan=%016llx lane=inproc\n", seed, t->plan_hash);
    return t;
}

/* open a trace bound to a detsim-seed v1 plan file (the lane-A effect table) */
static dt_trace *dt_open_seed(const char *path, const char *seed_path) {
    dt_seed *sd = (dt_seed *)calloc(1, sizeof(dt_seed));
    if (dt_seed_load(seed_path, sd) != 0) { free(sd); return NULL; }
    dt_trace *t = (dt_trace *)calloc(1, sizeof(dt_trace));
    t->hash = 0xcbf29ce484222325ULL;
    t->seed = sd->seed;
    t->rng = sd->seed ? sd->seed : 0x9e3779b97f4a7c15ULL;
    t->seedp = sd;
    t->plan_hash = sd->hash;
    t->f = fopen(path, "w");
    if (t->f) fprintf(t->f, "# detsim-trace v1 seed=%llu plan=%016llx lane=inproc\n", sd->seed, sd->hash);
    return t;
}

/* take the next unconsumed seed event with this op (e.g. "effect.rand",
 * "sched.pick", "clock.jump"); returns NULL when the table is exhausted.
 * Consumed events are logged in the trace as un-hashed comment lines. */
static const dt_sev *dt_seed_take(dt_trace *t, const char *op) {
    if (!t || !t->seedp) return NULL;
    dt_seed *sd = t->seedp;
    for (int i = 0; i < sd->n; i++) {
        dt_sev *e = &sd->ev[i];
        if (e->used || strcmp(e->op, op)) continue;
        e->used = 1;
        if (t->f) {
            char lb[160];
            dt_sev_line(e, lb, sizeof lb);
            fprintf(t->f, "# seed-event %s at=%llu\n", lb, t->events + 1);
        }
        return e;
    }
    return NULL;
}

static void dt_event(dt_trace *t, const char *name, const char *fmt, ...) {
    char detail[384];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof detail, fmt, ap);
    va_end(ap);
    t->events++;
    char line[640];
    int n = snprintf(line, sizeof line, "%llu|%s|%s|0\n", t->events, name, detail);
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    t->hash = dt_fnv(t->hash, line, (size_t)n);
    if (t->f) fwrite(line, 1, (size_t)n, t->f);
}

static unsigned long long dt_rand(dt_trace *t) {
    unsigned long long z = (t->rng += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static void dt_close(dt_trace *t) {
    if (!t) return;
    if (t->f) {
        fprintf(t->f, "# hash=%016llx events=%llu exit=0\n", t->hash, t->events);
        fclose(t->f);
    }
    if (t->seedp) free(t->seedp);
    free(t);
}

#endif

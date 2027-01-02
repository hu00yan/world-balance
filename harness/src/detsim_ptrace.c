/* detsim_ptrace.c — ptrace-based deterministic recorder, virtual clock,
 * fault injector and snapshot-branch engine for unmodified x86_64 Linux
 * binaries. Built with FTLC; uses raw syscalls for ptrace/personality so no
 * glibc multiarch headers are required.
 */
#define _GNU_SOURCE
#include "detsim.h"
#include "../../shared/vclock_core.h"
#include "../../shared/fault_core.h"
#include "../../shared/trace_decide.h"
#include "../../shared/seed_grammar.h"
#include "../../shared/ptrace_adapter.h"
#include "../../shared/timerq_core.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <unistd.h>

/* ---------- tiny syscalls FTLC's libc may not declare ---------- */
static long ds_syscall6(long n, long a, long b, long c, long d, long e, long f) {
    return syscall(n, a, b, c, d, e, f);
}
static long ds_ptrace(int req, pid_t pid, void *addr, void *data) {
    return ds_syscall6(101 /*SYS_ptrace*/, req, pid, (long)addr, (long)data, 0, 0);
}

static unsigned long long ds_state = 0x9e3779b97f4a7c15ULL;
static unsigned long long ds_prng(void) {
    unsigned long long z = (ds_state += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

unsigned long long ds_fnv1a(unsigned long long h, const void *p, size_t n) {
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ULL;
    }
    return h;
}

int ds_parse_u64(const char *s, unsigned long long *out) {
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 0);
    if (end == s) return -1;
    *out = v;
    return 0;
}

/* ---------- syscall name table ---------- */
static const struct { long nr; const char *name; } ds_syscalls[] = {
#include "syscalls_table.inc"
};
#define DS_NSYSCALLS (sizeof(ds_syscalls) / sizeof(ds_syscalls[0]))

const char *ds_syscall_name(long nr) {
    for (size_t i = 0; i < DS_NSYSCALLS; i++)
        if (ds_syscalls[i].nr == nr) return ds_syscalls[i].name;
    return NULL;
}

long ds_str_to_errno(const char *s) {
    if (!s || !*s) return 0;
    struct { const char *n; long v; } tab[] = {
        {"EPERM", 1}, {"ENOENT", 2}, {"EIO", 5}, {"EBADF", 9}, {"EAGAIN", 11},
        {"ENOMEM", 12}, {"EBUSY", 16}, {"ENODEV", 19}, {"ENOSPC", 28},
        {"EROFS", 30}, {"EPIPE", 32}, {"ENOTEMPTY", 39}, {"ECONNRESET", 104},
        {"ETIMEDOUT", 110}, {"EINTR", 4}, {"EINVAL", 22}, {"EDQUOT", 122},
    };
    for (size_t i = 0; i < sizeof(tab) / sizeof(tab[0]); i++)
        if (!strcmp(tab[i].n, s)) return tab[i].v;
    return strtol(s, NULL, 0);
}

/* ---------- unified seed plan: parse, canonical form, hash ---------- */
static ds_pev_kind ds_plan_kind_of(const char *op) {
    switch (sg_op_kind(op)) {
    case SG_CLOCK_JUMP: return DS_PEV_CLOCK_JUMP;
    case SG_DISK_ERRNO: return DS_PEV_DISK_ERRNO;
    case SG_NET_LOSS: return DS_PEV_NET_LOSS;
    case SG_NET_DELAY: return DS_PEV_NET_DELAY;
    case SG_SCHED_PICK: return DS_PEV_SCHED_PICK;
    case SG_PROC_KILL: return DS_PEV_PROC_KILL;
    case SG_PROC_PAUSE: return DS_PEV_PROC_PAUSE;
    case SG_EFFECT: return DS_PEV_EFFECT;
    default: return DS_PEV_UNKNOWN;
    }
}

static long ds_str_to_signal(const char *v) {
    struct { const char *n; long x; } tab[] = {
        {"SIGHUP", 1}, {"SIGINT", 2}, {"SIGQUIT", 3}, {"SIGABRT", 6}, {"SIGKILL", 9},
        {"SIGUSR1", 10}, {"SIGSEGV", 11}, {"SIGUSR2", 12}, {"SIGPIPE", 13}, {"SIGTERM", 15},
    };
    for (size_t i = 0; i < sizeof tab / sizeof tab[0]; i++)
        if (!strcmp(tab[i].n, v)) return tab[i].x;
    return strtol(v, NULL, 0);
}

static long ds_parse_ops_mask(const char *v) {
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
        else if (*p) m |= strtol(p, NULL, 0);
        p = c ? c + 1 : NULL;
    }
    return m ? m : 15;
}

int ds_plan_canonical_line(const ds_plan_ev *e, char *b, size_t cap) {
    int n;
    switch (e->kind) {
    case DS_PEV_CLOCK_JUMP:
        n = snprintf(b, cap, "clock.jump at=%ld ms=%ld", e->at, e->ms);
        if (e->until > 0) n += snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
        return n;
    case DS_PEV_DISK_ERRNO:
        n = snprintf(b, cap, "disk.errno at=%ld count=%ld errno=%ld ops=%ld", e->at, e->count,
                     e->err, e->ops);
        if (e->path[0]) n += snprintf(b + n, cap - (size_t)n, " path=%s", e->path);
        if (e->pct > 0) n += snprintf(b + n, cap - (size_t)n, " pct=%ld", e->pct);
        if (e->until > 0) n += snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
        return n;
    case DS_PEV_NET_LOSS:
        n = snprintf(b, cap, "net.loss at=%ld pct=%ld", e->at, e->pct);
        if (e->until > 0) n += snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
        return n;
    case DS_PEV_NET_DELAY:
        n = snprintf(b, cap, "net.delay at=%ld ms=%ld", e->at, e->ms);
        if (e->until > 0) n += snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
        return n;
    case DS_PEV_SCHED_PICK: return snprintf(b, cap, "sched.pick actor=%d at=%ld", e->actor, e->at);
    case DS_PEV_PROC_KILL:
        return snprintf(b, cap, "proc.kill at=%ld actor=%d count=%ld signal=%ld", e->at, e->actor,
                        e->count, e->signal ? e->signal : 9);
    case DS_PEV_PROC_PAUSE:
        n = snprintf(b, cap, "proc.pause at=%ld actor=%d", e->at, e->actor);
        if (e->until > 0) n += snprintf(b + n, cap - (size_t)n, " until=%ld", e->until);
        return n;
    case DS_PEV_EFFECT: return snprintf(b, cap, "%s at=%ld value=%s", e->op, e->at, e->value);
    default: return snprintf(b, cap, "%s at=%ld value=%s", e->op, e->at, e->value);
    }
}

static int ds_plan_cmp(const ds_plan_ev *evs, const char *lines, int stride, int a, int b) {
    if (evs[a].at != evs[b].at) return evs[a].at < evs[b].at ? -1 : 1;
    return strcmp(lines + (size_t)a * (size_t)stride, lines + (size_t)b * (size_t)stride);
}

unsigned long long ds_plan_hash(const ds_plan_ev *evs, int n, unsigned long long seed) {
    if (n > DS_MAX_PLAN) n = DS_MAX_PLAN;
    static char lines[DS_MAX_PLAN][320];
    int ord[DS_MAX_PLAN];
    for (int i = 0; i < n; i++) {
        ds_plan_canonical_line(&evs[i], lines[i], sizeof lines[i]);
        ord[i] = i;
    }
    for (int i = 1; i < n; i++) {
        int k = ord[i], j = i - 1;
        while (j >= 0 && ds_plan_cmp(evs, &lines[0][0], 320, ord[j], k) > 0) { ord[j + 1] = ord[j]; j--; }
        ord[j + 1] = k;
    }
    unsigned long long h = 0xcbf29ce484222325ULL;
    char hdr[48];
    int hl = snprintf(hdr, sizeof hdr, "seed=%llu\n", seed);
    h = ds_fnv1a(h, hdr, (size_t)hl);
    for (int i = 0; i < n; i++) {
        const char *l = lines[ord[i]];
        h = ds_fnv1a(h, l, strlen(l));
        h = ds_fnv1a(h, "\n", 1);
    }
    return h;
}

int ds_plan_has_kind(const ds_plan_ev *evs, int n, ds_pev_kind kind) {
    for (int i = 0; i < n; i++) if (evs[i].kind == kind) return 1;
    return 0;
}

/* Tokens each event op may carry. A token outside this set is a parse error:
 * silently dropping one would turn "50% of calls fail" into "every call fails". */
static int ds_plan_token_ok(const char *op, const char *k) {
    return sg_token_allowed(op, k);
}

int ds_plan_load_file(const char *path, ds_plan_ev *evs, int max, int *n_out,
                      unsigned long long *seed_out, unsigned long long *hash_out) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[512];
    int n = 0;
    unsigned long long seed = 0;
    int seed_set = 0;
    while (fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l && (line[l - 1] == '\n' || line[l - 1] == '\r' || line[l - 1] == ' ' || line[l - 1] == '\t')) line[--l] = 0;
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) continue;
        if (*p == '#') {
            char *sd = strstr(p, "seed=");
            if (sd && !seed_set) { seed = strtoull(sd + 5, NULL, 0); seed_set = 1; }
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
            if (nt > 1) { seed = strtoull(tok[1], NULL, 0); seed_set = 1; }
            continue;
        }
        if (n >= max) continue;
        ds_plan_ev *e = &evs[n];
        memset(e, 0, sizeof *e);
        e->kind = ds_plan_kind_of(tok[0]);
        if (e->kind == DS_PEV_UNKNOWN) {
            fprintf(stderr, "detsim: %s: unknown event op '%s' (seed not loaded)\n", path, tok[0]);
            fclose(f);
            return -2;
        }
        snprintf(e->op, sizeof e->op, "%s", tok[0]);
        e->at = 1;
        e->ops = 15;
        int has_at = 0;
        for (int i = 1; i < nt; i++) {
            char *eq = strchr(tok[i], '=');
            if (!eq) {
                if (e->kind == DS_PEV_EFFECT)
                    snprintf(e->value, sizeof e->value, "%s", tok[i]);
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
            if (!ds_plan_token_ok(tok[0], k)) {
                fprintf(stderr, "detsim: %s: unknown token '%s' for event '%s' (seed not loaded)\n",
                        path, k, tok[0]);
                fclose(f);
                return -2;
            }
            if (!strcmp(k, "at")) { e->at = atol(v); has_at = 1; }
            else if (!strcmp(k, "ms")) e->ms = atol(v);
            else if (!strcmp(k, "pct")) e->pct = atol(v);
            else if (!strcmp(k, "errno")) e->err = ds_str_to_errno(v);
            else if (!strcmp(k, "ops")) e->ops = ds_parse_ops_mask(v);
            else if (!strcmp(k, "count")) e->count = atol(v);
            else if (!strcmp(k, "actor")) e->actor = atoi(v);
            else if (!strcmp(k, "until")) e->until = atol(v);
            else if (!strcmp(k, "signal")) e->signal = ds_str_to_signal(v);
            else if (!strcmp(k, "path")) snprintf(e->path, sizeof e->path, "%s", v);
            else if (!strcmp(k, "value")) snprintf(e->value, sizeof e->value, "%s", v);
        }
        /* at defaults to 0 for effect-table entries (no sequence gate) */
        if (e->kind == DS_PEV_EFFECT && !has_at) e->at = 0;
        n++;
    }
    fclose(f);
    /* restore op names for effect lines whose op token we kept; but the
       token loop nulled '=' in-place only for later tokens, op is intact. */
    if (seed_out) *seed_out = seed;
    if (hash_out) *hash_out = ds_plan_hash(evs, n, seed);
    if (n_out) *n_out = n;
    return 0;
}

/* ---------- trace writer ---------- */
typedef struct {
    FILE *f;
    unsigned long long hash;
    unsigned long long events;
    int include_pid;
} ds_tracer;

static void tr_open(ds_tracer *t, const char *path, unsigned long long seed,
                    unsigned long long plan_hash, int include_pid) {
    t->hash = 0xcbf29ce484222325ULL;
    t->events = 0;
    t->include_pid = include_pid;
    t->f = NULL;
    if (path) {
        t->f = fopen(path, "w");
        if (t->f)
            fprintf(t->f, "# detsim-trace v1 seed=%llu plan=%016llx lane=ptrace\n", seed, plan_hash);
    }
}

/* un-hashed comment line: a seed-plan event that fired at trace seq N */
static void tr_note(ds_tracer *t, const char *fmt, ...) {
    if (!t->f) return;
    char b[384];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= (int)sizeof b - 1) n = (int)sizeof b - 1;
    b[n++] = '\n';
    fwrite("# ", 1, 2, t->f);
    fwrite(b, 1, (size_t)n, t->f);
}
static void tr_event(ds_tracer *t, unsigned long long seq, pid_t pid,
                     const char *name, const char *detail, long long ret) {
    char line[640];
    int n;
    if (t->include_pid) n = snprintf(line, sizeof line, "%llu|%d|%s|%s|%lld\n", seq, (int)pid, name, detail, ret);
    else n = snprintf(line, sizeof line, "%llu|%s|%s|%lld\n", seq, name, detail, ret);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    t->hash = ds_fnv1a(t->hash, line, (size_t)n);
    t->events++;
    if (t->f) fwrite(line, 1, (size_t)n, t->f);
}
static void tr_close(ds_tracer *t, int exit_code) {
    if (t->f) {
        fprintf(t->f, "# hash=%016llx events=%llu exit=%d\n", t->hash, t->events, exit_code);
        fclose(t->f);
        t->f = NULL;
    }
}

/* ---------- tracee memory helpers (process_vm_readv/writev) ---------- */
struct ds_iov { void *base; size_t len; };
static int read_mem(pid_t pid, unsigned long addr, void *buf, size_t len) {
    struct ds_iov li = {buf, len}, ri = {(void *)addr, len};
    long r = syscall(310 /*process_vm_readv*/, (long)pid, (long)&li, 1L, (long)&ri, 1L, 0L);
    if (r != (long)len) {
        if (getenv("DETSIM_DEBUG")) fprintf(stderr, "read_mem fail pid=%d addr=%lx want=%zu got=%ld errno=%d\n", (int)pid, addr, len, r, errno);
        return -1;
    }
    return 0;
}
static int write_mem(pid_t pid, unsigned long addr, const void *buf, size_t len) {
    struct ds_iov li = {(void *)buf, len}, ri = {(void *)addr, len};
    long r = syscall(311 /*process_vm_writev*/, (long)pid, (long)&li, 1L, (long)&ri, 1L, 0L);
    if (r == (long)len) return 0;
    /* read-only mapping (e.g. vDSO): fall back to PTRACE_POKEDATA word writes */
    const unsigned char *in = (const unsigned char *)buf;
    size_t done = 0;
    while (done < len) {
        unsigned long a = addr + done;
        unsigned long aligned = a & ~7UL;
        size_t off = a - aligned;
        errno = 0;
        long w = 0;
        if (ds_ptrace(DS_PTRACE_PEEKDATA, pid, (void *)aligned, &w) != 0) {
            if (getenv("DETSIM_DEBUG")) fprintf(stderr, "poke read fail pid=%d addr=%lx errno=%d\n", (int)pid, aligned, errno);
            return -1;
        }
        unsigned char tmp[8];
        memcpy(tmp, &w, 8);
        size_t n = 8 - off;
        if (n > len - done) n = len - done;
        memcpy(tmp + off, in + done, n);
        memcpy(&w, tmp, 8);
        if (ds_ptrace(DS_PTRACE_POKEDATA, pid, (void *)aligned, (void *)w) != 0) {
            if (getenv("DETSIM_DEBUG")) fprintf(stderr, "poke write fail pid=%d addr=%lx errno=%d\n", (int)pid, aligned, errno);
            return -1;
        }
        done += n;
    }
    return 0;
}

static int read_cstr(pid_t pid, unsigned long addr, char *out, size_t max) {
    if (!addr || max == 0) { if (max) out[0] = 0; return -1; }
    size_t i = 0;
    for (; i + 1 < max; i += 8) {
        unsigned char w[8];
        if (read_mem(pid, addr + i, w, 8) != 0) break;
        for (size_t k = 0; k < 8 && i + k + 1 < max; k++) {
            out[i + k] = (char)w[k];
            if (!w[k]) return 0;
        }
        if (i + 8 >= max) break;
    }
    out[i < max ? i : max - 1] = 0;
    return 0;
}

/* ---------- per-process state ---------- */
typedef enum { ACT_NONE = 0, ACT_SKIP, ACT_CLOCK, ACT_GTOD, ACT_TIME, ACT_GETRANDOM, ACT_SLEEP, ACT_TIMES } ds_act;

enum { PS_READY = 1, PS_RUNNING = 2, PS_PARKED = 3, PS_GONE = 4 };

/* why a tracee is parked in the serial scheduler */
enum { PARK_NONE = 0, PARK_FUTEX = 1, PARK_KERNEL = 2, PARK_SLEEP = 3 };

typedef struct {
    pid_t pid;
    int used;
    int in_sys;
    unsigned long long seq;   /* syscall-sequence number assigned at entry */
    long nr;
    unsigned long long args[6];
    ds_act act;
    long long fake_ret;
    int fake_wait_ord;
    int fake_wait_status;
    int fake_wait_valid;
    int buf_digest_at_exit;   /* buffer at args[1], length = ret (read/pread) */
    unsigned long long sleep_ns; /* virtual time to advance for a skipped sleep */
    unsigned long long sleep_until; /* serial sleep park: virtual deadline */
    unsigned long long sleep_at;    /* serial sleep park: virtual time at park */
    int park_reason;          /* serial scheduler: PARK_* */
    pid_t tgid;               /* thread group id (from /proc) */
    int data_digest_at_entry; /* already appended to detail at entry */
    char detail[384];
    char fault[40];
    int vdso_tried;
    int net_delay_ms;         /* resolved at syscall entry */
    /* serial scheduler state */
    int state;
    int ord;                  /* 1-based tracee ordinal (sched.pick actor) */
    unsigned long park_addr;  /* futex wait piggyback for deterministic park */
    unsigned park_val;
    int pending_stop;         /* serial mode: initial stop of a pre-registered child */
    int ppid_ord;             /* deterministic parent ord for getppid */
    int urandom_fd;           /* read from /dev/urandom or /dev/random */
    /* virtual epoll timeout: the kernel wait is infinite, the deadline is virtual */
    unsigned long long poll_deadline;
    int poll_armed;
    int poll_woke;
    char open_path[96];       /* path argument of the open/openat in flight */
} ds_proc;

#define DS_MAX_PROCS 128
typedef struct {
    ds_proc procs[DS_MAX_PROCS];
    ds_tracer tr;
    ds_cfg cfg;
    ds_plan_ev plan[DS_MAX_PLAN];
    int plan_n;
    unsigned long long seq;
    unsigned long long virt_ns;
    int jump_done;
    /* exit accounting */
    int root_exited;
    int root_status;
    pid_t root;
    long long stop_reason; /* 0 normal, 1 max_events */
    /* serial scheduler */
    int next_ord;
    pid_t wake_pid;           /* tracee woken by an expired virtual timeout */
    long sched_pt;            /* 1-based schedule decision counter */
    int forced_actor;         /* sched.pick target requested for the current decision */
    int forced_pt;
    pid_t running_pid;
    int last_ord;             /* ordinal of the last tracee that ran */
    long long synth_seq;      /* synthetic deterministic ids for untraced clone children */
    long ephem_seq;           /* deterministic peer ports assigned on accept() */
    struct { pid_t target; int sender; } sigsend[128];
    int sigsend_n;
    struct { int real; int virt; } shmid[32];
    int shmid_n;
    int next_shmid;
    struct { pid_t pid; int ord; int status; int taken; } dead[64];
    int dead_n;
    /* fd -> path map for the disk.errno `path=` filter (filled at open/openat exit) */
    struct { pid_t pid; int fd; char path[96]; } fdpath[64];
    int fdpath_n;
    tq_t tq;
} ds_state_t;

static void ds_timer_drain(ds_state_t *S) {
    S->tq.clock = S->virt_ns;
    uint64_t id = 0, now = 0;
    while (tq_step(&S->tq, &id, &now)) {
        tr_note(&S->tr, "timer expiry id=%llu now=%llu seq=%llu",
                (unsigned long long)id, (unsigned long long)now, S->seq);
    }
}

static void ds_time_advance(ds_state_t *S, unsigned long long ns) {
    S->virt_ns += ns;
    ds_timer_drain(S);
}

static ds_proc *proc_find(ds_state_t *S, pid_t pid) {
    for (int i = 0; i < DS_MAX_PROCS; i++)
        if (S->procs[i].used && S->procs[i].pid == pid) return &S->procs[i];
    return NULL;
}
static pid_t proc_tgid(pid_t pid) {
    char path[64], line[256];
    snprintf(path, sizeof path, "/proc/%d/status", (int)pid);
    FILE *f = fopen(path, "r");
    if (!f) return pid;
    pid_t tg = pid;
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "Tgid:", 5)) { tg = (pid_t)atoi(line + 5); break; }
    }
    fclose(f);
    return tg;
}

static ds_proc *proc_add(ds_state_t *S, pid_t pid) {
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        if (!S->procs[i].used) {
            ds_proc *p = &S->procs[i];
            memset(p, 0, sizeof(*p));
            p->used = 1;
            p->pid = pid;
            p->tgid = proc_tgid(pid);
            p->ord = ++S->next_ord;   /* stable 1-based tracee ordinal, used in traces */
            p->ppid_ord = 1;
            return p;
        }
    }
    return NULL;
}

static int ord_for_real(ds_state_t *S, pid_t pid) {
    for (int i = 0; i < DS_MAX_PROCS; i++)
        if (S->procs[i].used && S->procs[i].pid == pid) return S->procs[i].ord;
    for (int i = 0; i < S->dead_n; i++)
        if (S->dead[i].pid == pid) return S->dead[i].ord;
    return 0;
}

static void remember_dead(ds_state_t *S, pid_t pid, int ord, int status) {
    for (int i = 0; i < S->dead_n; i++)
        if (S->dead[i].pid == pid) {
            S->dead[i].ord = ord; S->dead[i].status = status; S->dead[i].taken = 0; return;
        }
    if (S->dead_n < 64) {
        S->dead[S->dead_n].pid = pid; S->dead[S->dead_n].ord = ord;
        S->dead[S->dead_n].status = status; S->dead[S->dead_n].taken = 0; S->dead_n++;
    }
}

/* a child the tracer already reaped: hand its wait status to a tracee's wait4 */
static int dead_wait_take(ds_state_t *S, long want_ord, int *status_out) {
    for (int i = 0; i < S->dead_n; i++) {
        if (S->dead[i].taken) continue;
        if (want_ord <= 0 || S->dead[i].ord == want_ord) {
            S->dead[i].taken = 1;
            *status_out = S->dead[i].status;
            return S->dead[i].ord;
        }
    }
    return 0;
}

static pid_t real_for_virt(ds_state_t *S, unsigned long long v) {
    for (int i = 0; i < DS_MAX_PROCS; i++)
        if (S->procs[i].used && (unsigned long long)S->procs[i].ord == v)
            return S->procs[i].pid;
    return 0;
}

/* remember which tracee ordinal sent a signal to target: the receiving tracee reads the
 * sender from siginfo.si_pid (nginx logs "signal N received from <pid>"), which otherwise
 * carries the host pid and fills the trace with non-deterministic bytes. */
static void sig_sender_record(ds_state_t *S, pid_t target, int sender) {
    if (target <= 0 || !sender) return;
    for (int i = 0; i < S->sigsend_n; i++)
        if (S->sigsend[i].target == target) { S->sigsend[i].sender = sender; return; }
    if (S->sigsend_n < 128) {
        S->sigsend[S->sigsend_n].target = target;
        S->sigsend[S->sigsend_n].sender = sender;
        S->sigsend_n++;
    }
}
static int sig_sender_take(ds_state_t *S, pid_t target) {
    for (int i = S->sigsend_n - 1; i >= 0; i--)
        if (S->sigsend[i].target == target) {
            int s = S->sigsend[i].sender;
            S->sigsend[i] = S->sigsend[S->sigsend_n - 1];
            S->sigsend_n--;
            return s;
        }
    return 0;
}

static int get_regs(pid_t pid, ds_regs *r) {
    return ds_ptrace(DS_PTRACE_GETREGS, pid, NULL, r) == 0 ? 0 : -1;
}
static int set_regs(pid_t pid, ds_regs *r) {
    return ds_ptrace(DS_PTRACE_SETREGS, pid, NULL, r) == 0 ? 0 : -1;
}

/* ---------- vDSO + auxv helpers: deterministic clock and AT_RANDOM ---------- */
static int auxv_get(pid_t pid, unsigned long want, unsigned long *out) {
    char path[64], buf[4096];
    snprintf(path, sizeof path, "/proc/%d/auxv", (int)pid);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    for (size_t i = 0; i + 16 <= n; i += 16) {
        unsigned long type, val;
        memcpy(&type, buf + i, 8);
        memcpy(&val, buf + i + 8, 8);
        if (type == want) { *out = val; return 0; }
        if (type == 0) break;
    }
    return -1;
}

static int auxv_ehdr(pid_t pid, unsigned long *out) {
    return auxv_get(pid, DS_AT_SYSINFO_EHDR, out);
}

static void patch_at_random(pid_t pid, unsigned long long seed, int ord) {
    unsigned long ptr = 0;
    if (auxv_get(pid, 25 /*AT_RANDOM*/, &ptr) != 0 || !ptr) return;
    unsigned char b[16];
    unsigned long long z = seed ^ ((unsigned long long)(ord ? ord : 1) * 0x9e3779b97f4a7c15ULL);
    for (int i = 0; i < 16; i++) {
        z += 0x9e3779b97f4a7c15ULL;
        unsigned long long x = z;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        b[i] = (unsigned char)(x ^ (x >> 31));
    }
    write_mem(pid, ptr, b, 16);
}

static int vdso_patch_one(pid_t pid, unsigned long ehdr, unsigned long symtab,
                          unsigned long strtab, unsigned long nsyms,
                          const char *name, long sysnr) {
    for (unsigned long i = 0; i < nsyms && i < 512; i++) {
        unsigned char se[24];
        if (read_mem(pid, symtab + i * 24, se, 24) != 0) return -1;
        unsigned int st_name;
        unsigned long long st_value;
        memcpy(&st_name, se, 4);
        memcpy(&st_value, se + 8, 8);
        if (!st_name || !st_value) continue;
        char nm[96];
        if (read_cstr(pid, strtab + st_name, nm, sizeof nm) != 0) continue;
        if (strcmp(nm, name) != 0) continue;
        unsigned char code[8] = {0xb8, 0, 0, 0, 0, 0x0f, 0x05, 0xc3};
        unsigned int nr = (unsigned int)sysnr;
        memcpy(code + 1, &nr, 4);
        if (write_mem(pid, ehdr + st_value, code, 8) != 0) return -1;
        return 0;
    }
    return -1;
}

static int patch_vdso(pid_t pid) {
    unsigned long ehdr = 0;
    if (auxv_ehdr(pid, &ehdr) != 0 || !ehdr) return -1;
    unsigned char hdr[64];
    if (read_mem(pid, ehdr, hdr, 64) != 0) return -1;
    if (hdr[0] != 0x7f || hdr[1] != 'E' || hdr[2] != 'L' || hdr[3] != 'F') return -1;
    unsigned long phoff; unsigned short phentsize, phnum;
    memcpy(&phoff, hdr + 0x20, 8);
    memcpy(&phentsize, hdr + 0x36, 2);
    memcpy(&phnum, hdr + 0x38, 2);
    unsigned long dyn = 0, dynsz = 0;
    for (unsigned short i = 0; i < phnum && i < 16; i++) {
        unsigned char ph[56];
        if (read_mem(pid, ehdr + phoff + (unsigned long)i * phentsize, ph, phentsize > 56 ? 56 : phentsize) != 0) return -1;
        unsigned int ptype; unsigned long pvaddr, psz;
        memcpy(&ptype, ph, 4);
        memcpy(&pvaddr, ph + 0x10, 8);
        memcpy(&psz, ph + 0x28, 8);
        if (ptype == 2 /*PT_DYNAMIC*/) { dyn = ehdr + pvaddr; dynsz = psz; break; }
    }
    if (!dyn) return -1;
    unsigned long symtab = 0, strtab = 0, hash = 0, gnuhash = 0;
    for (unsigned long off = 0; off + 16 <= dynsz && off < 4096; off += 16) {
        unsigned char de[16];
        if (read_mem(pid, dyn + off, de, 16) != 0) break;
        unsigned long tag, val;
        memcpy(&tag, de, 8);
        memcpy(&val, de + 8, 8);
        if (tag == 5) strtab = ehdr + val;
        else if (tag == 6) symtab = ehdr + val;
        else if (tag == 4) hash = ehdr + val;
        else if (tag == 0x6ffffef5UL) gnuhash = ehdr + val;
        else if (tag == 0) break;
    }
    if (!symtab || !strtab) return -1;
    unsigned long nsyms = 64;
    if (hash) {
        unsigned int nchain = 0;
        if (read_mem(pid, hash + 4, &nchain, 4) == 0 && nchain) nsyms = nchain;
    } else if (gnuhash) {
        /* approx: max bucket depth; vDSO is tiny, 128 symbols is plenty */
        nsyms = 128;
    }
    int ok = 0;
    ok += vdso_patch_one(pid, ehdr, symtab, strtab, nsyms, "__vdso_clock_gettime", DS_NR_clock_gettime) == 0;
    ok += vdso_patch_one(pid, ehdr, symtab, strtab, nsyms, "__vdso_gettimeofday", DS_NR_gettimeofday) == 0;
    ok += vdso_patch_one(pid, ehdr, symtab, strtab, nsyms, "__vdso_time", DS_NR_time) == 0;
    return ok > 0 ? 0 : -1;
}

/* ---------- detail building ---------- */
static void det_cat(char *det, size_t cap, const char *fmt, ...) {
    size_t n = strlen(det);
    if (n + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(det + n, cap - n, fmt, ap);
    va_end(ap);
}

static const char *det_ptrword(unsigned long long v) { return v ? "ptr" : "null"; }

/* Absolute paths are normalized to their basename in traces so a checkout's
 * directory does not change a same-seed trace hash. */
static const char *det_trace_path(const char *p, char *buf, size_t cap) {
    char cwd[512];
    if (!strcmp(p, ".") || (getcwd(cwd, sizeof cwd) && !strcmp(p, cwd))) {
        snprintf(buf, cap, "<cwd>");
        return buf;
    }
    const char *b = strrchr(p, '/');
    if (b && b[1]) p = b + 1;
    snprintf(buf, cap, "%s", p);
    return buf;
}

static void det_cat_a(char *det, size_t cap, int idx, unsigned long long v, int *first) {
    if (!*first) det_cat(det, cap, " ");
    *first = 0;
    if (ds_ptr_like(v)) det_cat(det, cap, "a%d=ptr", idx);
    else det_cat(det, cap, "a%d=%llx", idx, v);
}

/* /proc/<pid>/{stat,maps,smaps} carry per-run addresses and counters: the digest of
 * their contents is ASLR- and layout-dependent, so the read is recorded as `data=proc`
 * (content not hashed) the same way /proc/meminfo already is. */
static int proc_maps_like(const char *fp) {
    if (strncmp(fp, "/proc/", 6)) return 0;
    size_t n = strlen(fp);
    return (n > 5 && !strcmp(fp + n - 5, "/stat")) ||
           (n > 5 && !strcmp(fp + n - 5, "/maps")) ||
           (n > 6 && !strcmp(fp + n - 6, "/smaps")) ||
           (n > 10 && !strcmp(fp + n - 10, "/numa_maps"));
}

static unsigned long long digest_mem(pid_t pid, unsigned long addr, size_t len) {
    unsigned long long h = 0xcbf29ce484222325ULL;
    unsigned char buf[2048];
    size_t done = 0;
    while (done < len) {
        size_t n = len - done;
        if (n > sizeof buf) n = sizeof buf;
        if (read_mem(pid, addr + done, buf, n) != 0) break;
        h = ds_fnv1a(h, buf, n);
        done += n;
    }
    return h;
}

/* Hash a sockaddr without uninitialised padding.  AF_UNIX pathname sockets are
 * hashed up to the terminating NUL (addrlen is normally sizeof(sockaddr_un)). */
static unsigned long long digest_sockaddr(pid_t pid, unsigned long addr, size_t len) {
    unsigned char b[256];
    if (len > sizeof b) len = sizeof b;
    if (len == 0 || read_mem(pid, addr, b, len) != 0)
        return digest_mem(pid, addr, len);
    unsigned short fam = 0;
    if (len >= 2) memcpy(&fam, b, 2);
    size_t n = len;
    if (fam == 1 /*AF_UNIX*/ && len > 2) {
        if (b[2] == 0) {
            n = len; /* abstract namespace: length is meaningful */
        } else {
            size_t i = 2;
            while (i < len && b[i] != 0) i++;
            n = i;
        }
    }
    return ds_fnv1a(0xcbf29ce484222325ULL, b, n);
}

/* Number of real arguments for x86_64 syscalls that reach the generic detail
 * path.  Unused argument registers can hold uninitialised values; they must not
 * enter the trace digest. */
static int ds_syscall_nargs(long nr) {
    switch (nr) {
    case 15: case 24: case 39: case 102: case 104: case 107: case 108: case 110:
    case 112: case 152: case 162: case 186: case 219:
        return 0;
    case 12: case 22: case 57: case 58: case 59: case 63: case 80: case 284:
    case 291: case 294: case 306:
        return 1;
    case 11: case 26: case 27: case 28: case 33: case 40: case 48: case 51: case 52:
    case 77: case 79: case 82: case 83: case 85: case 90: case 91: case 97: case 98:
    case 137: case 138: case 140: case 142: case 143: case 145: case 146: case 147:
    case 148: case 149: case 150: case 158: case 160: case 161: case 200: case 224:
    case 225: case 226: case 227: case 229: case 255: case 273: case 282: case 283:
    case 287: case 288: case 290: case 293: case 317: case 329: case 332:
        return 2;
    case 7: case 8: case 10: case 16: case 19: case 20: case 32: case 54: case 55: case 72: case 78: case 89:
    case 92: case 93: case 141: case 144: case 203: case 204: case 213: case 217:
    case 222: case 234: case 246: case 254: case 258: case 263: case 268: case 269:
    case 274: case 292: case 300: case 309: case 314: case 318: case 324: case 325:
    case 330: case 334: case 425: case 426: case 427: case 432: case 433: case 434:
    case 435:
        return 3;
    case 13: case 14: case 61: case 223: case 233: case 257: case 260: case 262: case 264:
    case 267: case 276: case 278: case 280: case 286: case 289: case 302: case 307:
    case 315: case 424: case 428: case 429: case 430: case 431:
        return 4;
    case 56: case 23: case 188: case 247: case 271: case 299: case 316:
        return 5;
    case 9: case 270: case 275: case 326:
        return 6;
    default:
        return 4;
    }
}

static void build_entry_detail(ds_state_t *S, ds_proc *ps, const ds_regs *r,
                               pid_t pid, long nr, const unsigned long long a[6]) {
    ps->detail[0] = 0;
    char tmp[160], trp[160];
    switch (nr) {
    case DS_NR_read: case DS_NR_pread64:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld cnt=%llu", (long long)a[0], a[2]);
        if (nr == DS_NR_read) ps->buf_digest_at_exit = 1;
        break;
    case DS_NR_write: case DS_NR_pwrite64: {
        size_t len = a[2] > 4096 ? 4096 : (size_t)a[2];
        unsigned long long d = digest_mem(pid, a[1], len);
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld cnt=%llu data=%016llx", (long long)a[0], a[2], d);
        break;
    }
    case DS_NR_open:
        read_cstr(pid, a[0], tmp, sizeof tmp);
        det_cat(ps->detail, sizeof ps->detail, "path=%s flags=%llu", det_trace_path(tmp, trp, sizeof trp), a[1]);
        break;
    case DS_NR_openat:
        read_cstr(pid, a[1], tmp, sizeof tmp);
        det_cat(ps->detail, sizeof ps->detail, "dirfd=%lld path=%s flags=%llu", (long long)a[0], det_trace_path(tmp, trp, sizeof trp), a[2]);
        break;
    case DS_NR_close:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld", (long long)a[0]);
        break;
    case DS_NR_clock_gettime:
        det_cat(ps->detail, sizeof ps->detail, "clk=%llu", a[0]);
        break;
    case DS_NR_clock_getres:
        if (a[0] <= 15)
            det_cat(ps->detail, sizeof ps->detail, "clk=%llu res=%s", a[0], det_ptrword(a[1]));
        else
            det_cat(ps->detail, sizeof ps->detail, "clk=opaque res=%s", det_ptrword(a[1]));
        break;
    case DS_NR_gettimeofday:
        det_cat(ps->detail, sizeof ps->detail, "tv=%s tz=%s", det_ptrword(a[0]), det_ptrword(a[1]));
        break;
    case DS_NR_time:
        det_cat(ps->detail, sizeof ps->detail, "tloc=%s", det_ptrword(a[0]));
        break;
    case DS_NR_getrandom:
        det_cat(ps->detail, sizeof ps->detail, "len=%llu flags=%llu", a[1], a[2]);
        break;
    case DS_NR_nanosleep: {
        unsigned char tsb[16];
        if (read_mem(pid, a[0], tsb, 16) == 0) {
            long s, ns;
            memcpy(&s, tsb, 8);
            memcpy(&ns, tsb + 8, 8);
            det_cat(ps->detail, sizeof ps->detail, "sec=%ld nsec=%ld", s, ns);
        } else det_cat(ps->detail, sizeof ps->detail, "req=%s", det_ptrword(a[0]));
        break;
    }
    case DS_NR_clock_nanosleep: {
        unsigned char tsb[16];
        long s = 0, ns = 0;
        if (read_mem(pid, a[2], tsb, 16) == 0) {
            memcpy(&s, tsb, 8);
            memcpy(&ns, tsb + 8, 8);
        }
        det_cat(ps->detail, sizeof ps->detail, "clk=%llu flags=%llu sec=%ld nsec=%ld", a[0], a[1], s, ns);
        break;
    }
    case DS_NR_socket:
        det_cat(ps->detail, sizeof ps->detail, "domain=%llu type=%llu proto=%llu", a[0], a[1], a[2]);
        break;
    case DS_NR_socketpair:
        det_cat(ps->detail, sizeof ps->detail, "domain=%llu type=%llu proto=%llu", a[0], a[1], a[2]);
        break;
    case DS_NR_connect: case DS_NR_bind: {
        size_t len = a[2] > 128 ? 128 : (size_t)a[2];
        unsigned long long d = digest_sockaddr(pid, a[1], len);
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld addrlen=%llu addr=%016llx", (long long)a[0], a[2], d);
        break;
    }
    case DS_NR_listen:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld backlog=%llu", (long long)a[0], a[1]);
        break;
    case DS_NR_accept: case DS_NR_accept4:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld flags=%llu", (long long)a[0], a[2]);
        break;
    case DS_NR_sendto: {
        size_t len = a[2] > 4096 ? 4096 : (size_t)a[2];
        unsigned long long d = digest_mem(pid, a[1], len);
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld len=%llu data=%016llx", (long long)a[0], a[2], d);
        if (a[4] && a[5]) {
            unsigned long long ad = digest_sockaddr(pid, a[4], a[5] > 128 ? 128 : (size_t)a[5]);
            det_cat(ps->detail, sizeof ps->detail, " addr=%016llx", ad);
        }
        break;
    }
    case DS_NR_recvfrom:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld cnt=%llu", (long long)a[0], a[2]);
        ps->buf_digest_at_exit = 2; /* buffer at args[1] length = ret */
        break;
    case DS_NR_sendmsg: case DS_NR_recvmsg:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld msg=%s flags=%llu", (long long)a[0], det_ptrword(a[1]), a[2]);
        break;
    case DS_NR_fsync: case DS_NR_fdatasync:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld", (long long)a[0]);
        break;
    case DS_NR_fsync_range:
        det_cat(ps->detail, sizeof ps->detail, "fd=%lld", (long long)a[0]);
        break;
    case DS_NR_munmap:
        det_cat(ps->detail, sizeof ps->detail, "a0=%s len=%llu", det_ptrword(a[0]), a[1]);
        break;
    case DS_NR_mprotect:
        det_cat(ps->detail, sizeof ps->detail, "a0=%s len=%llu prot=%llu", det_ptrword(a[0]), a[1], a[2]);
        break;
    case DS_NR_mmap:
        det_cat(ps->detail, sizeof ps->detail, "a0=%s len=%llu prot=%llu flags=%llu", det_ptrword(a[0]), a[1], a[2], a[3]);
        break;
    case DS_NR_futex: {
        unsigned long long val = a[2];
        if (S && S->cfg.serial) {
            ds_proc *cp = proc_find(S, (pid_t)val);
            if (cp && cp->ord) val = (unsigned long long)cp->ord;
        }
        det_cat(ps->detail, sizeof ps->detail, "uaddr=%s op=%llu val=%llu", det_ptrword(a[0]), a[1], val);
        break;
    }
    case DS_NR_epoll_wait: case DS_NR_epoll_pwait:
        det_cat(ps->detail, sizeof ps->detail, "epfd=%lld maxevents=%lld timeout=%lld", (long long)a[0], (long long)a[2], (long long)a[3]);
        break;
    case 203: case 204: { /* sched_setaffinity / sched_getaffinity */
        unsigned long long v = a[0];
        if (v) {
            ds_proc *cp = proc_find(S, (pid_t)v);
            if (cp && cp->ord) v = (unsigned long long)cp->ord;
        }
        det_cat(ps->detail, sizeof ps->detail, "pid=%llu size=%llu mask=%s", v, a[1], det_ptrword(a[2]));
        break;
    }
    case DS_NR_exit: case DS_NR_exit_group:
        det_cat(ps->detail, sizeof ps->detail, "status=%llu", a[0]);
        break;
    case DS_NR_execve:
        read_cstr(pid, a[0], tmp, sizeof tmp);
        det_cat(ps->detail, sizeof ps->detail, "path=%s", det_trace_path(tmp, trp, sizeof trp));
        break;
    case DS_NR_unlink: case DS_NR_unlinkat:
        read_cstr(pid, nr == DS_NR_unlink ? a[0] : a[1], tmp, sizeof tmp);
        det_cat(ps->detail, sizeof ps->detail, "path=%s", det_trace_path(tmp, trp, sizeof trp));
        break;
    default: {
        int n = ds_syscall_nargs(nr);
        if (n > 6) n = 6;
        int first = 1;
        for (int i = 0; i < n; i++) det_cat_a(ps->detail, sizeof ps->detail, i, a[i], &first);
        if (first) det_cat(ps->detail, sizeof ps->detail, "args=none");
        break;
    }
    }
    (void)S; (void)ps; (void)r;
}

static int disk_op_matches(int ops, long nr) {
    return td_disk_op_matches(ops, (int)nr);
}

static int is_sockio(long nr) {
    return td_is_sockio((int)nr);
}

/* deterministic fault draw: a pure function of (seed, seq), never a shared PRNG, so a
 * pct decision is reproducible from the seed alone. */
static int ds_fault_roll(unsigned long long seed, unsigned long long seq) {
    return (int)fc_roll(seed, seq);
}

static int ds_glob_match(const char *pat, const char *s) {
    return ps_glob_match(pat, s);
}

/* active for at <= seq < until (until 0 = open-ended) */
static int ds_window_active(const ds_plan_ev *pe, unsigned long long seq) {
    return fc_window_active(seq, (unsigned long long)pe->at,
                            pe->until > 0 ? (unsigned long long)pe->until : 0);
}

static void ds_fdpath_set(ds_state_t *S, pid_t pid, int fd, const char *path) {
    for (int i = 0; i < S->fdpath_n; i++)
        if (S->fdpath[i].pid == pid && S->fdpath[i].fd == fd) {
            snprintf(S->fdpath[i].path, sizeof S->fdpath[i].path, "%s", path);
            return;
        }
    if (S->fdpath_n < 64) {
        S->fdpath[S->fdpath_n].pid = pid;
        S->fdpath[S->fdpath_n].fd = fd;
        snprintf(S->fdpath[S->fdpath_n].path, sizeof S->fdpath[S->fdpath_n].path, "%s", path);
        S->fdpath_n++;
    }
}

static void ds_fdpath_del(ds_state_t *S, pid_t pid, int fd) {
    for (int i = 0; i < S->fdpath_n; i++)
        if (S->fdpath[i].pid == pid && S->fdpath[i].fd == fd) {
            S->fdpath[i] = S->fdpath[--S->fdpath_n];
            return;
        }
}

static const char *ds_fdpath_get(ds_state_t *S, pid_t pid, int fd) {
    for (int i = 0; i < S->fdpath_n; i++)
        if (S->fdpath[i].pid == pid && S->fdpath[i].fd == fd) return S->fdpath[i].path;
    return NULL;
}

/* ---------- syscall stop handling ---------- */
static void handle_stop(ds_state_t *S, ds_proc *ps) {
    ds_regs r;
    if (get_regs(ps->pid, &r) != 0) return;
    const ds_cfg *cfg = &S->cfg;

    if (!ps->in_sys) {
        /* ---- entry ---- */
        S->seq++;
        ps->seq = S->seq;
        ps->in_sys = 1;
        ps->nr = (long)r.orig_rax;
        ps->args[0] = r.rdi; ps->args[1] = r.rsi; ps->args[2] = r.rdx;
        ps->args[3] = r.r10; ps->args[4] = r.r8;  ps->args[5] = r.r9;
        ps->act = ACT_NONE;
        ps->fake_ret = 0;
        ps->fake_wait_valid = 0;
        ps->buf_digest_at_exit = 0;
        ps->sleep_ns = 0;
        ps->sleep_until = 0;
        ps->sleep_at = 0;
        ps->park_reason = PARK_NONE;
        ps->fault[0] = 0;
        ps->urandom_fd = 0;
        ps->poll_armed = 0;
        ps->poll_woke = 0;
        long nr = ps->nr;
        const unsigned long long *a = ps->args;
        build_entry_detail(S, ps, &r, ps->pid, nr, a);
        if (nr == DS_NR_read || nr == DS_NR_pread64) {
            const char *fp = ds_fdpath_get(S, ps->pid, (int)a[0]);
            if (fp && (!strcmp(fp, "/dev/urandom") || !strcmp(fp, "/dev/random")))
                ps->urandom_fd = 1;
        }
        if (nr == DS_NR_shmat || nr == DS_NR_shmctl || nr == DS_NR_shmdt) {
            for (int k = 0; k < S->shmid_n; k++)
                if ((unsigned long long)S->shmid[k].virt == a[0]) {
                    r.rdi = (unsigned long long)S->shmid[k].real;
                    set_regs(ps->pid, &r);
                    break;
                }
        }
        if (nr == 62 /*kill*/ || nr == 200 /*tkill*/ || nr == 234 /*tgkill*/ || nr == 61 /*wait4*/) {
            pid_t rp = real_for_virt(S, a[0]);
            if (rp) { r.rdi = (unsigned long long)rp; set_regs(ps->pid, &r); }
            if (nr == 234 /*tgkill*/) {
                pid_t rt = real_for_virt(S, a[1]);
                if (rt) { r.rsi = (unsigned long long)rt; set_regs(ps->pid, &r); }
            }
            if (nr != 61 && rp) sig_sender_record(S, rp, ps->ord);
        }
        if (nr == 247 /*waitid*/ && a[0] == 1 /*P_PID*/) {
            pid_t rp = real_for_virt(S, a[1]);
            if (rp) { r.rsi = (unsigned long long)rp; set_regs(ps->pid, &r); }
        }
        /* a child the tracer already reaped: synthesize wait4 so Tcl exec / popen /
         * multiprocessing see the child status instead of ECHILD */
        if (nr == 61 /*wait4*/ && ps->act == ACT_NONE) {
            int stw = 0;
            int ordw = dead_wait_take(S, (long)a[0], &stw);
            if (ordw > 0) {
                ps->act = ACT_SKIP;
                ps->fake_ret = ordw;
                ps->fake_wait_ord = ordw;
                ps->fake_wait_status = stw;
                ps->fake_wait_valid = 1;
            }
        }
        /* pid arguments beyond wait/kill: nginx's master hands the worker its (virtual)
         * pid to fcntl(F_SETOWN) on the channel socket; passing the ordinal to the kernel
         * makes the spawn fail with ESRCH. Translate owner / scheduler / priority pids. */
        if (nr == 72 /*fcntl*/ && (long)a[1] == 8 /*F_SETOWN*/) {
            pid_t rp = real_for_virt(S, a[2]);
            if (rp) { r.rdx = (unsigned long long)rp; set_regs(ps->pid, &r); }
        } else if (nr == 72 /*fcntl*/ && (long)a[1] == 15 /*F_SETOWN_EX*/) {
            int owner[2];
            if (read_mem(ps->pid, (unsigned long)a[2], owner, 8) == 0) {
                pid_t rp = real_for_virt(S, (unsigned)owner[1]);
                if (rp) {
                    owner[1] = rp;
                    write_mem(ps->pid, (unsigned long)a[2], owner, 8);
                }
            }
        } else if (nr == 203 /*sched_setaffinity*/ || nr == 204 /*sched_getaffinity*/ ||
                   nr == 142 /*sched_setparam*/ || nr == 143 /*sched_getparam*/ ||
                   nr == 144 /*sched_setscheduler*/ || nr == 145 /*sched_getscheduler*/ ||
                   nr == 146 /*sched_rr_get_interval*/ || nr == 274 /*get_robust_list*/ ||
                   nr == 434 /*pidfd_open*/ || nr == 129 /*rt_sigqueueinfo*/) {
            pid_t rp = real_for_virt(S, a[0]);
            if (rp) {
                r.rdi = (unsigned long long)rp;
                set_regs(ps->pid, &r);
                if (nr == 129) sig_sender_record(S, rp, ps->ord);
            }
        } else if (nr == 140 /*getpriority*/ || nr == 141 /*setpriority*/) {
            if ((long)a[0] == 0 /*PRIO_PROCESS*/) {
                pid_t rp = real_for_virt(S, a[1]);
                if (rp) { r.rsi = (unsigned long long)rp; set_regs(ps->pid, &r); }
            }
        } else if (nr == 297 /*rt_tgsigqueueinfo*/) {
            pid_t rp = real_for_virt(S, a[0]);
            pid_t rt = real_for_virt(S, a[1]);
            if (rp) { r.rdi = (unsigned long long)rp; set_regs(ps->pid, &r); }
            if (rt) { r.rsi = (unsigned long long)rt; set_regs(ps->pid, &r); }
            if (rp) sig_sender_record(S, rp, ps->ord);
        }
        /* epoll wait with a finite timeout: the kernel wait becomes infinite and the
         * timeout is measured on the virtual clock, so a poll timeout never races the
         * real-time arrival of an event from another tracee. */
        if ((nr == DS_NR_epoll_wait || nr == DS_NR_epoll_pwait) && (long)a[3] > 0) {
            ps->poll_deadline = S->virt_ns + (unsigned long long)(long)a[3] * 1000000ULL;
            ps->poll_armed = 1;
            r.r10 = (unsigned long long)-1;
            set_regs(ps->pid, &r);
        }
        ps->open_path[0] = 0;
        if (nr == DS_NR_open || nr == DS_NR_openat) {
            char opb[96];
            read_cstr(ps->pid, nr == DS_NR_open ? a[0] : a[1], opb, sizeof opb);
            snprintf(ps->open_path, sizeof ps->open_path, "%s", opb);
            if (nr == DS_NR_openat) {
                /* resolve relative to the tracee's cwd best-effort: keep the raw argument */
                for (char *q = ps->open_path; *q; q++) if (*q == '\n') *q = ' ';
            }
        } else if (nr == DS_NR_close) {
            ds_fdpath_del(S, ps->pid, (int)a[0]);
        }

        /* ---- seed plan: clock jumps (each fires once at/after its `at`) ---- */
        for (;;) {
            int cji = ds_ps_clock_jump_idx(S->plan, S->plan_n, S->seq, S->cfg.seed);
            if (cji < 0) break;
            ds_plan_ev *pe = &S->plan[cji];
            S->virt_ns = vc_advance_ms(S->virt_ns, (unsigned long long)pe->ms);
            pe->fired_at = (long)S->seq;
            tr_note(&S->tr, "seed-event clock.jump at=%ld ms=%ld seq=%llu", pe->at, pe->ms, S->seq);
        }

        if (cfg->virtclock) {
            int real_sleep = 0;
            if (!cfg->serial &&
                (nr == DS_NR_nanosleep || nr == DS_NR_clock_nanosleep || nr == DS_NR_pause)) {
                int nproc = 0;
                for (int i = 0; i < DS_MAX_PROCS; i++) if (S->procs[i].used) nproc++;
                /* concurrent lane with threads: a skipped sleep becomes a busy loop
                   (memcached's clock thread), so leave the sleep to the kernel */
                if (nproc > 1) real_sleep = 1;
            }
            if (!real_sleep && (nr == DS_NR_nanosleep || nr == DS_NR_clock_nanosleep || nr == DS_NR_pause)) {
                ps->act = ACT_SKIP; ps->fake_ret = 0; strcpy(ps->fault, "virt_sleep");
                /* virtual time advances to the requested deadline (TTL timers work) */
                if (nr == DS_NR_nanosleep && a[0]) {
                    unsigned char tsb[16];
                    if (read_mem(ps->pid, (unsigned long)a[0], tsb, 16) == 0) {
                        long s_, ns_; memcpy(&s_, tsb, 8); memcpy(&ns_, tsb + 8, 8);
                        if (s_ >= 0 && ns_ >= 0 && ns_ < 1000000000L)
                            ps->sleep_ns = vc_dur_ns((unsigned long long)s_, (unsigned long long)ns_);
                    }
                } else if (nr == DS_NR_clock_nanosleep && a[2]) {
                    unsigned char tsb[16];
                    if (read_mem(ps->pid, (unsigned long)a[2], tsb, 16) == 0) {
                        long s_, ns_; memcpy(&s_, tsb, 8); memcpy(&ns_, tsb + 8, 8);
                        if (s_ >= 0 && ns_ >= 0 && ns_ < 1000000000L) {
                            unsigned long long dur = vc_dur_ns((unsigned long long)s_, (unsigned long long)ns_);
                            if (a[1] & 1ULL) {
                                ps->sleep_ns = vc_abs_delta(S->virt_ns, dur);
                            } else {
                                ps->sleep_ns = dur;
                            }
                        }
                    }
                }
                /* Serial lane: a positive sleep is a virtual-time park, not an immediate
                 * return. The clock only advances once every tracee is waiting and no
                 * tracee is blocked in a kernel syscall (external world), so a periodic
                 * timer thread (memcached's clock thread) cannot spin the virtual clock. */
                if (cfg->serial && ps->sleep_ns > 0) {
                    ps->act = ACT_SLEEP;
                    ps->sleep_at = S->virt_ns;
                    ps->sleep_until = S->virt_ns + ps->sleep_ns;
                    ps->sleep_ns = 0; /* granted amount is recorded at wake */
                }
            } else if (!real_sleep && nr == 100 /*times*/) {
                ps->act = ACT_TIMES;
            } else if (!real_sleep) {
                int va = td_vclock_action(1, (int)nr);
                if (va == TD_ACT_CLOCK) ps->act = ACT_CLOCK;
                else if (va == TD_ACT_GTOD) ps->act = ACT_GTOD;
                else if (va == TD_ACT_TIME) ps->act = ACT_TIME;
                else if (va == TD_ACT_GETRANDOM) ps->act = ACT_GETRANDOM;
            }
        }
        /* ---- seed plan: net loss / net delay: the last event with at<=seq is active ---- */
        ps->net_delay_ms = 0;
        if (is_sockio(nr)) {
            long pct = 0, dms = 0;
            int nli = ds_ps_net_loss_apply(S->plan, S->plan_n, S->seq, S->cfg.seed);
            if (nli >= 0) pct = S->plan[nli].pct;
            int ndi = ds_ps_net_delay_apply(S->plan, S->plan_n, S->seq, S->cfg.seed);
            if (ndi >= 0) dms = S->plan[ndi].ms;
            ps->net_delay_ms = (int)dms;
            if (pct > 0) {
                int roll = ds_fault_roll(S->cfg.seed, S->seq);
                if (roll < pct) {
                    ps->act = ACT_SKIP;
                    if (nr == DS_NR_sendto) ps->fake_ret = (long long)a[2];
                    else if (nr == DS_NR_sendmsg) ps->fake_ret = 0;
                    else ps->fake_ret = -DS_EAGAIN;
                    strcpy(ps->fault, "net_loss");
                }
            }
        }
        /* ---- seed plan: disk errno (first matching event wins; count 0 = unlimited) ---- */
        {
            unsigned char path_ok[DS_MAX_PLAN];
            for (int pi = 0; pi < S->plan_n; pi++) {
                ds_plan_ev *pe = &S->plan[pi];
                path_ok[pi] = 1;
                if (pe->kind != DS_PEV_DISK_ERRNO || !pe->path[0]) continue;
                const char *fp = NULL;
                if (nr == DS_NR_open || nr == DS_NR_openat) fp = ps->open_path;
                else fp = ds_fdpath_get(S, ps->pid, (int)a[0]);
                if (!fp || !ds_glob_match(pe->path, fp)) path_ok[pi] = 0;
            }
            int di = ds_ps_disk_errno_apply(S->plan, S->plan_n, (int)nr, (long)a[0],
                                            path_ok, S->seq, S->cfg.seed);
            if (di >= 0) {
                ds_plan_ev *pe = &S->plan[di];
                ps->act = ACT_SKIP;
                ps->fake_ret = -(long long)pe->err;
                strcpy(ps->fault, "disk_errno");
                pe->fired_at = (long)S->seq;
                if (pe->fired == 1)
                    tr_note(&S->tr, "seed-event disk.errno at=%ld errno=%ld ops=%ld seq=%llu",
                            pe->at, pe->err, pe->ops, S->seq);
            }
        }
        /* ---- seed plan: proc.pause — no progress inside [at, until): the sequence skips the
         * window, so the paused tracee (and, with one tracee, the run) executes nothing until
         * the window closes.  Deterministic: seq becomes `until` and nothing else moves. ---- */
        {
            unsigned long long actor = (ps->pid == S->root) ? 0 : (unsigned long long)ps->ord;
            int ppi = ds_ps_proc_pause_idx(S->plan, S->plan_n, actor, S->seq, S->cfg.seed);
            if (ppi >= 0) {
                ds_plan_ev *pe = &S->plan[ppi];
                if (!pe->fired) {
                    pe->fired = 1;
                    pe->fired_at = (long)S->seq;
                    tr_note(&S->tr, "seed-event proc.pause at=%ld actor=%d until=%ld seq=%llu",
                            pe->at, pe->actor, pe->until, S->seq);
                }
                if (S->seq < (unsigned long long)pe->until) S->seq = (unsigned long long)pe->until;
                ps->seq = S->seq;
            }
        }
        /* ---- seed plan: proc.kill — signal tracee `actor` at its sequence point ---- */
        {
            unsigned long long actor = (ps->pid == S->root) ? 0 : (unsigned long long)ps->ord;
            int pki = ds_ps_proc_kill_idx(S->plan, S->plan_n, actor, S->seq, S->cfg.seed);
            if (pki >= 0) {
                ds_plan_ev *pe = &S->plan[pki];
                int sig = (int)(pe->signal ? pe->signal : 9);
                pid_t target = 0;
                for (int k = 0; k < DS_MAX_PROCS; k++) {
                    ds_proc *q = &S->procs[k];
                    if (!q->used) continue;
                    if (pe->actor == 0 ? (q->pid == S->root) : (q->ord == pe->actor)) target = q->pid;
                }
                if (target && kill(target, sig) == 0) {
                    pe->fired++;
                    pe->fired_at = (long)S->seq;
                    tr_note(&S->tr, "seed-event proc.kill at=%ld actor=%d count=%ld signal=%d seq=%llu",
                            pe->at, pe->actor, pe->count, sig, S->seq);
                }
            }
        }
        if (ps->act == ACT_SKIP || ps->act == ACT_SLEEP) {
            r.orig_rax = DS_NR_getpid;
            set_regs(ps->pid, &r);
        }
    } else {
        /* ---- exit ---- */
        ps->in_sys = 0;
        long nr = ps->nr;
        long long ret = (long long)r.rax;
        int need_setregs = 0;
        int proc_volatile = 0;
        if (ps->poll_woke && (nr == DS_NR_epoll_wait || nr == DS_NR_epoll_pwait)) {
            ps->poll_woke = 0;
            ps->poll_armed = 0;
            if (ret == -EINTR) { ret = 0; r.rax = 0; need_setregs = 1; }
        }

        if (ps->act == ACT_SKIP) {
            ret = ps->fake_ret;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
            if (ps->fake_wait_valid) {
                if (ps->args[1]) {
                    int stw = ps->fake_wait_status;
                    write_mem(ps->pid, (unsigned long)ps->args[1], &stw, sizeof stw);
                }
                if (ps->args[3]) {
                    unsigned char rz[144];
                    memset(rz, 0, sizeof rz);
                    write_mem(ps->pid, (unsigned long)ps->args[3], rz, sizeof rz);
                }
                det_cat(ps->detail, sizeof ps->detail, " fake_status=%d", ps->fake_wait_status);
            }
            if (ps->sleep_ns) {
                tq_arm(&S->tq, (uint64_t)ps->pid, S->virt_ns + ps->sleep_ns, 0);
                ds_time_advance(S, ps->sleep_ns);
                det_cat(ps->detail, sizeof ps->detail, " advance_ns=%llu", ps->sleep_ns);
            }
        } else if (ps->act == ACT_SLEEP) {
            /* the clock was advanced to ps->sleep_until when the tracee was woken */
            ret = ps->fake_ret;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
            det_cat(ps->detail, sizeof ps->detail, " advance_ns=%llu", ps->sleep_ns);
        } else if (ps->act == ACT_TIMES) {
            long long ns = (long long)S->virt_ns;
            S->virt_ns += (unsigned long long)cfg->virt_step_ns;
            long long ticks = (ns - (long long)cfg->virt_epoch_sec * 1000000000LL) / 10000000LL;
            ret = ticks;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
            if (ps->args[0]) {
                long tv[4] = { ticks, 0, 0, 0 };
                write_mem(ps->pid, ps->args[0], tv, sizeof tv);
            }
            det_cat(ps->detail, sizeof ps->detail, " ticks=%lld", ticks);
        } else if (ps->act == ACT_CLOCK) {
            long long ns = (long long)S->virt_ns;
            S->virt_ns += (unsigned long long)cfg->virt_step_ns;
            long ts[2];
            ts[0] = ns / 1000000000LL;
            ts[1] = ns % 1000000000LL;
            if (write_mem(ps->pid, ps->args[1], ts, 16) != 0) { /* ignore */ }
            ret = 0;
            r.rax = 0;
            need_setregs = 1;
            det_cat(ps->detail, sizeof ps->detail, " ts=%lld.%09ld", (long long)ts[0], ts[1]);
        } else if (ps->act == ACT_GTOD) {
            long long ns = (long long)S->virt_ns;
            S->virt_ns += (unsigned long long)cfg->virt_step_ns;
            long tv[2];
            tv[0] = ns / 1000000000LL;
            tv[1] = (ns % 1000000000LL) / 1000;
            if (write_mem(ps->pid, ps->args[0], tv, 16) != 0) { /* ignore */ }
            ret = 0;
            r.rax = 0;
            need_setregs = 1;
            det_cat(ps->detail, sizeof ps->detail, " tv=%lld.%06ld", (long long)tv[0], tv[1]);
        } else if (ps->act == ACT_TIME) {
            long long ns = (long long)S->virt_ns;
            S->virt_ns += (unsigned long long)cfg->virt_step_ns;
            ret = ns / 1000000000LL;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
            if (ps->args[0]) {
                long t = (long)ret;
                write_mem(ps->pid, ps->args[0], &t, 8);
            }
            det_cat(ps->detail, sizeof ps->detail, " t=%lld", ret);
        } else if (ps->act == ACT_GETRANDOM) {
            if (ret > 0) {
                size_t len = (size_t)ps->args[1];
                if (len > 4096) len = 4096;
                if (len == 0) len = (size_t)ret;
                unsigned char buf[4096];
                for (size_t i = 0; i < len; i++) buf[i] = (unsigned char)(ds_prng() & 0xff);
                write_mem(ps->pid, ps->args[0], buf, len);
                unsigned long long h = ds_fnv1a(0xcbf29ce484222325ULL, buf, len);
                det_cat(ps->detail, sizeof ps->detail, " data=%016llx", h);
                /* short kernel return (common on first getrandom in containers) is
                   normalized to the requested length so both reps are identical */
                ret = (long long)len;
                r.rax = (unsigned long long)ret;
                need_setregs = 1;
            }
        }
        if (ps->urandom_fd && ret > 0) {
            size_t len = (size_t)ps->args[2];
            if (len > 4096) len = 4096;
            if (len == 0) len = (size_t)ret;
            unsigned char buf[4096];
            for (size_t i = 0; i < len; i++) buf[i] = (unsigned char)(ds_prng() & 0xff);
            write_mem(ps->pid, ps->args[1], buf, len);
            unsigned long long h = ds_fnv1a(0xcbf29ce484222325ULL, buf, len);
            det_cat(ps->detail, sizeof ps->detail, " data=%016llx", h);
            ret = (long long)len;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
            ps->buf_digest_at_exit = 0;
        }
        if (nr == DS_NR_shmget && ret >= 0) {
            int real = (int)ret, virt = 0;
            for (int k = 0; k < S->shmid_n; k++)
                if (S->shmid[k].real == real) { virt = S->shmid[k].virt; break; }
            if (!virt) {
                virt = ++S->next_shmid;
                if (S->shmid_n < 32) { S->shmid[S->shmid_n].real = real; S->shmid[S->shmid_n].virt = virt; S->shmid_n++; }
            }
            ret = virt;
            r.rax = (unsigned long long)ret;
            need_setregs = 1;
        }
        if ((nr == DS_NR_open || nr == DS_NR_openat) && ret >= 0 && ps->open_path[0])
            ds_fdpath_set(S, ps->pid, (int)ret, ps->open_path);
        /* kernel-assigned ephemeral client ports leak into logs (nginx "accept: 127.0.0.1:P"):
         * rewrite the accepted peer address port to a deterministic seeded value */
        if ((nr == 43 /*accept*/ || nr == 288 /*accept4*/) && ret >= 0 && ps->args[1]) {
            int alen = 0;
            if (read_mem(ps->pid, (unsigned long)ps->args[2], &alen, 4) == 0 && alen >= 4) {
                unsigned char sa[128];
                if (alen > 128) alen = 128;
                if (read_mem(ps->pid, (unsigned long)ps->args[1], sa, alen) == 0) {
                    unsigned short fam = 0;
                    memcpy(&fam, sa, 2);
                    if (fam == 2 /*AF_INET*/ || fam == 10 /*AF_INET6*/) {
                        unsigned p = 40000 + (unsigned)(++S->ephem_seq % 20000);
                        sa[2] = (unsigned char)(p >> 8);
                        sa[3] = (unsigned char)(p & 0xff);
                        write_mem(ps->pid, (unsigned long)ps->args[1], sa, alen);
                        det_cat(ps->detail, sizeof ps->detail, " peerport=%u", p);
                    }
                }
            }
        }
        /* sysinfo(2) carries live host load average (os.getloadavg / regrtest progress):
         * write a deterministic struct so stdout and the trace stay reproducible */
        if (nr == 99 /*sysinfo*/ && ret == 0 && ps->args[0]) {
            unsigned char si[112];
            memset(si, 0, sizeof si);
            long uptime = (long)((S->virt_ns - (unsigned long long)S->cfg.virt_epoch_sec * 1000000000ULL) / 1000000000ULL);
            unsigned long tot = 8589934592UL, fre = 4294967296UL;
            unsigned short procs = 1;
            unsigned int mem_unit = 1;
            memcpy(si, &uptime, 8);
            memcpy(si + 32, &tot, 8);
            memcpy(si + 40, &fre, 8);
            memcpy(si + 80, &procs, 2);
            memcpy(si + 104, &mem_unit, 4);
            write_mem(ps->pid, (unsigned long)ps->args[0], si, sizeof si);
        }
        if (ps->buf_digest_at_exit && ret > 0) {
            size_t len = (size_t)ret > 4096 ? 4096 : (size_t)ret;
            const char *fp = ps->buf_digest_at_exit == 1 ? ds_fdpath_get(S, ps->pid, (int)ps->args[0]) : NULL;
            if (fp && (!strcmp(fp, "/proc/meminfo") || proc_maps_like(fp)))
                proc_volatile = 1;
            /* netlink dumps (Go net.Interfaces / route lookups) carry live host state */
            if (!proc_volatile && ps->buf_digest_at_exit == 2 && ps->args[4] && ps->args[5]) {
                unsigned short fam = 0;
                if (read_mem(ps->pid, (unsigned long)ps->args[4], &fam, 2) == 0 && fam == 16)
                    proc_volatile = 2;
            }
            /* /proc/loadavg is live host state: regrtest prints it in its progress line.
             * Rewrite the buffer with a fixed value so both the trace digest and stdout
             * are deterministic. */
            if (fp && !strcmp(fp, "/proc/loadavg")) {
                const char *v = "0.00 0.00 0.00 1/512 2048\n";
                size_t vn = strlen(v);
                if (vn > len) vn = len;
                write_mem(ps->pid, ps->args[1], v, vn);
                size_t rest = len - vn;
                while (rest) {
                    char pad[64];
                    memset(pad, ' ', sizeof pad);
                    size_t c = rest > sizeof pad ? sizeof pad : rest;
                    write_mem(ps->pid, ps->args[1] + vn, pad, c);
                    vn += c;
                    rest -= c;
                }
            }
            if (proc_volatile == 1) {
                det_cat(ps->detail, sizeof ps->detail, " data=proc");
            } else if (proc_volatile == 2) {
                det_cat(ps->detail, sizeof ps->detail, " data=netlink");
            } else {
                unsigned long long d = digest_mem(ps->pid, ps->args[1], len);
                det_cat(ps->detail, sizeof ps->detail, " data=%016llx", d);
            }
        }
        if (ps->fault[0]) {
            det_cat(ps->detail, sizeof ps->detail, " FAULT=%s", ps->fault);
        }

        const char *nm = ds_syscall_name(nr);
        char nmbuf[32];
        if (!nm) { snprintf(nmbuf, sizeof nmbuf, "sys_%ld", nr); nm = nmbuf; }
        /* serial mode: the trace records deterministic tracee ordinals instead of pids */
        long long logged_ret = ret;
        if (proc_volatile) logged_ret = 1;
        int pid_virt = 0;
        if (ret > 0) {
            /* any return value that is a traced pid/tid (clone, gettid, getpid, ...)
               is recorded and returned as the deterministic tracee ordinal (always,
               not only in serial mode: glibc calls gettid on every thread start) */
            ds_proc *cp = proc_find(S, (pid_t)ret);
            if (nr == DS_NR_getppid) {
                logged_ret = cp && cp->ord ? cp->ord : (ps->ppid_ord ? ps->ppid_ord : 1);
                pid_virt = 1;
            } else if (nr == 39 /*getpid*/ || nr == DS_NR_gettid) {
                if (cp && cp->ord) { logged_ret = cp->ord; pid_virt = 1; }
            } else if (nr == 56 /*clone*/ || nr == 57 /*fork*/ || nr == 58 /*vfork*/ || nr == DS_NR_clone3) {
                if (!cp) cp = proc_add(S, (pid_t)ret);
                if (cp && cp->ord) logged_ret = cp->ord;
                else logged_ret = 1000000LL + (++S->synth_seq);
                pid_virt = 1;
            } else if (nr == 61 /*wait4*/ || nr == 247 /*waitid*/) {
                int o = ord_for_real(S, (pid_t)ret);
                if (o) { logged_ret = o; pid_virt = 1; }
            } else if (nr == 72 /*fcntl*/ && (long)ps->args[1] == 9 /*F_GETOWN*/) {
                int o = ord_for_real(S, (pid_t)ret);
                if (o) { logged_ret = o; pid_virt = 1; }
            } else if (cp && cp->ord) {
                logged_ret = cp->ord;
            }
        }
        if (pid_virt) {
            r.rax = (unsigned long long)logged_ret;
            need_setregs = 1;
        }
        if ((nr == DS_NR_mmap || nr == 12 /*brk*/ || nr == 25 /*mremap*/ || nr == DS_NR_shmat) &&
            ret > 0 && ds_ptr_like((unsigned long long)ret)) {
            logged_ret = (long long)DS_PTR_RET;
        }
        /* FLT-3: net.delay advances the virtual clock deterministically; no wall sleep */
        if (is_sockio(nr) && ps->net_delay_ms > 0) {
            unsigned long long dns = (unsigned long long)ps->net_delay_ms * VC_NS_PER_MS;
            ds_time_advance(S, (unsigned long long)ps->net_delay_ms * VC_NS_PER_MS);
            det_cat(ps->detail, sizeof ps->detail, " FAULT=net_delay advance_ns=%llu", dns);
        }
        tr_event(&S->tr, ps->seq, ps->ord ? ps->ord : ps->pid, nm, ps->detail, logged_ret);

        if (need_setregs) set_regs(ps->pid, &r);
    }
}

/* ---------- main run loop ---------- */
void ds_cfg_init(ds_cfg *c) {
    memset(c, 0, sizeof(*c));
    c->seed = 1;
    c->virtclock = 1;
    c->virt_epoch_sec = 1700000000L;
    c->virt_step_ns = 1000000L;
}

/* ---------- serial deterministic scheduler (multi-tracee, sched.pick plan) ---------- */
/* A syscall the kernel cannot block in for this call: timeout 0 polls, non-blocking
 * sockets, regular files, WNOHANG waits. These run to completion inside the tracee's
 * turn instead of being parked, so their completion order never depends on wall time. */
static int fd_never_blocks(pid_t pid, long fd) {
    char p[64];
    struct stat st;
    snprintf(p, sizeof p, "/proc/%d/fd/%ld", (int)pid, fd);
    if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) return 1;
    FILE *f;
    snprintf(p, sizeof p, "/proc/%d/fdinfo/%ld", (int)pid, fd);
    f = fopen(p, "r");
    if (!f) return 0;
    char line[256];
    int nb = 0;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "flags:", 6) == 0) {
            unsigned long fl = strtoul(line + 6, NULL, 8);
            if (fl & 04000UL) nb = 1;   /* O_NONBLOCK */
            break;
        }
    }
    fclose(f);
    return nb;
}

static int syscall_never_blocks(ds_proc *ps) {
    long nr = ps->nr;
    const unsigned long long *a = ps->args;
    switch (nr) {
    case DS_NR_epoll_wait:
    case DS_NR_epoll_pwait:
        return (long)a[3] == 0;
    case 7: /* poll */
        return (int)a[2] == 0;
    case 271: /* ppoll */ {
        if (!a[2]) return 0;
        long long ts[2];
        if (read_mem(ps->pid, (unsigned long)a[2], ts, 16) == 0)
            return ts[0] == 0 && ts[1] == 0;
        return 0;
    }
    case 0: case 17: case 19: case 45: case 47: /* read/pread64/readv/recvfrom/recvmsg */
    case 42: case 43: case 288:                    /* connect/accept/accept4 */
        return fd_never_blocks(ps->pid, (long)a[0]);
    case 61:  /* wait4 */
        return ((int)a[2] & 1) != 0;   /* WNOHANG */
    case 247: /* waitid */
        return ((int)a[3] & 1) != 0;   /* WNOHANG */
    }
    return 0;
}

static long plan_pick_actor(ds_state_t *S, long pt) {
    for (int i = 0; i < S->plan_n; i++) {
        ds_plan_ev *pe = &S->plan[i];
        if (pe->kind == DS_PEV_SCHED_PICK && !pe->fired && pe->at == pt) {
            pe->fired = 1;
            pe->fired_at = pt;
            return pe->actor;
        }
    }
    return -1;
}

static int ds_is_blocking_syscall(long nr) {
    switch (nr) {
    case 0:   /* read */
    case 7:   /* poll */
    case 17:  /* pread64 */
    case 19:  /* readv */
    case 23:  /* select */
    case 42:  /* connect */
    case 43:  /* accept */
    case 45:  /* recvfrom */
    case 47:  /* recvmsg */
    case 61:  /* wait4 */
    case 232: /* epoll_wait */
    case 247: /* waitid */
    case 270: /* pselect6 */
    case 271: /* ppoll */
    case 281: /* epoll_pwait */
    case 288: /* accept4 */
        return 1;
    }
    return 0;
}

static int futex_would_block(ds_proc *ps, const unsigned long long *a) {
    if (ps->nr != DS_NR_futex) return 0;
    long op = (long)a[1] & 0x7f;
    if (op != 0 /*FUTEX_WAIT*/ && op != 9 /*FUTEX_WAIT_BITSET*/) return 0;
    unsigned v = 0;
    if (read_mem(ps->pid, (unsigned long)a[0], &v, 4) != 0) return 0;
    if (v != (unsigned)(a[2] & 0xffffffffULL)) return 0;
    ps->park_addr = (unsigned long)a[0];
    ps->park_val = v;
    return 1;
}

static int serial_pick(ds_state_t *S) {
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        ds_proc *p = &S->procs[i];
        if (!p->used || p->state != PS_PARKED) continue;
        if (p->park_reason == PARK_SLEEP) {
            if (p->sleep_until <= S->virt_ns) {
                p->sleep_ns = S->virt_ns - p->sleep_at;
                p->park_reason = PARK_NONE;
                p->state = PS_READY;
            }
            continue;
        }
        if (p->park_reason == PARK_FUTEX) {
            unsigned v = 0;
            if (p->park_addr && read_mem(p->pid, p->park_addr, &v, 4) == 0 && v != p->park_val) {
                p->park_reason = PARK_NONE;
                p->state = PS_READY;
            }
        }
        if (p->park_reason == PARK_KERNEL && p->poll_armed && p->poll_deadline <= S->virt_ns) {
            p->poll_armed = 0;
            p->poll_woke = 1;
            S->wake_pid = p->pid;
            syscall(SYS_tgkill, p->tgid > 0 ? p->tgid : p->pid, p->pid, SIGURG);
        }
    }
    int target = S->forced_actor;
    S->forced_actor = 0;
    if (target > 0) {
        for (int i = 0; i < DS_MAX_PROCS; i++)
            if (S->procs[i].used && S->procs[i].state == PS_READY && S->procs[i].ord == target)
                return S->procs[i].pid;
    }
    int best = -1, best_ord = 0x7fffffff;
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        ds_proc *p = &S->procs[i];
        if (!p->used || p->state != PS_READY) continue;
        if (p->ord > S->last_ord && p->ord < best_ord) { best_ord = p->ord; best = i; }
    }
    if (best < 0)
        for (int i = 0; i < DS_MAX_PROCS; i++) {
            ds_proc *p = &S->procs[i];
            if (!p->used || p->state != PS_READY) continue;
            if (p->ord < best_ord) { best_ord = p->ord; best = i; }
        }
    return best >= 0 ? S->procs[best].pid : 0;
}

/* Blocking wait on one tracee with a millisecond budget (SIGALRM). Returns the pid on
 * a stop, 0 on timeout, -1 on error. Replaces the 1 ms waitpid(WNOHANG)+usleep poll
 * loops: the lane sleeps in the kernel and wakes the moment the tracee stops. */
static volatile sig_atomic_t ds_alarm_hit;
static void ds_alarm_handler(int sig) { (void)sig; ds_alarm_hit = 1; }
static void ds_alarm_install(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = ds_alarm_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    sigaction(SIGALRM, &sa, NULL);
}
static pid_t ds_wait_pid_ms(pid_t pid, int *st, int ms) {
    struct itimerval it;
    memset(&it, 0, sizeof it);
    it.it_value.tv_sec = ms / 1000;
    it.it_value.tv_usec = (long)(ms % 1000) * 1000;
    if (it.it_value.tv_sec == 0 && it.it_value.tv_usec == 0) it.it_value.tv_usec = 1000;
    ds_alarm_hit = 0;
    setitimer(ITIMER_REAL, &it, NULL);
    pid_t r;
    for (;;) {
        r = waitpid(pid, st, DS_WALL);
        if (r >= 0) break;
        if (errno == EINTR) { if (ds_alarm_hit) { r = 0; break; } continue; }
        break;
    }
    struct itimerval off;
    memset(&off, 0, sizeof off);
    setitimer(ITIMER_REAL, &off, NULL);
    return r;
}

static pid_t serial_parked_stop(ds_state_t *S, int *st_out) {
    /* Deterministic completion order: the oldest outstanding blocking syscall
     * (smallest seq, tie-break tracee ordinal) is the only one serviced. */
    int best = -1, best_ord = 0;
    unsigned long long best_seq = ~0ULL;
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        ds_proc *p = &S->procs[i];
        if (!p->used || p->state != PS_PARKED || p->park_reason != PARK_KERNEL) continue;
        if (p->seq < best_seq || (p->seq == best_seq && p->ord < best_ord)) {
            best_seq = p->seq;
            best_ord = p->ord;
            best = i;
        }
    }
    if (best < 0) return 0;
    int st = 0;
    pid_t r = waitpid(S->procs[best].pid, &st, WNOHANG | DS_WALL);
    if (r == S->procs[best].pid) { *st_out = st; return r; }
    return 0;
}


static pid_t serial_parked_cand(ds_state_t *S) {
    int best = -1, best_ord = 0;
    unsigned long long best_seq = ~0ULL;
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        ds_proc *p = &S->procs[i];
        if (!p->used || p->state != PS_PARKED || p->park_reason != PARK_KERNEL) continue;
        if (p->seq < best_seq || (p->seq == best_seq && p->ord < best_ord)) {
            best_seq = p->seq; best_ord = p->ord; best = i;
        }
    }
    return best < 0 ? 0 : S->procs[best].pid;
}

/* Fallback for a syscall that never completes (a blocking wait on a stopped
 * child, a read on a pipe nobody writes): the next completed kernel syscall in
 * submit order is serviced so the lane makes progress. */
static pid_t serial_parked_any(ds_state_t *S, int *st_out) {
    unsigned long long lo_seq = 0;
    int lo_ord = 0, have = 0;
    for (;;) {
        int best = -1, best_ord = 0;
        unsigned long long best_seq = ~0ULL;
        for (int i = 0; i < DS_MAX_PROCS; i++) {
            ds_proc *p = &S->procs[i];
            if (!p->used || p->state != PS_PARKED || p->park_reason != PARK_KERNEL) continue;
            if (have && (p->seq < lo_seq || (p->seq == lo_seq && p->ord <= lo_ord))) continue;
            if (p->seq < best_seq || (p->seq == best_seq && p->ord < best_ord)) {
                best_seq = p->seq; best_ord = p->ord; best = i;
            }
        }
        if (best < 0) return 0;
        int st = 0;
        pid_t r = waitpid(S->procs[best].pid, &st, WNOHANG | DS_WALL);
        if (r == S->procs[best].pid) { *st_out = st; return r; }
        lo_seq = best_seq; lo_ord = best_ord; have = 1;
    }
}

static void serial_kill_rest(ds_state_t *S, pid_t keep) {
    for (int i = 0; i < DS_MAX_PROCS; i++) {
        ds_proc *q = &S->procs[i];
        if (!q->used || q->pid == keep) continue;
        pid_t kq = q->pid;
        kill(kq, SIGKILL);
        ds_ptrace(DS_PTRACE_CONT, kq, NULL, (void *)(long)SIGKILL);
        int qst = 0;
        for (int tries = 0; tries < 2000; tries++) {
            pid_t r = waitpid(kq, &qst, WNOHANG | DS_WALL);
            if (r == kq || r < 0) break;
            usleep(1000);
        }
        q->used = 0;
        q->state = PS_GONE;
    }
}

static void serial_run(ds_state_t *S, pid_t child, long opts, int *alive) {
    ds_alarm_install();
    S->next_ord = 0;   /* renumber deterministically from 1; sched.pick actors are 1-based */
    for (int i = 0; i < DS_MAX_PROCS; i++)
        if (S->procs[i].used) { S->procs[i].state = PS_READY; S->procs[i].ord = ++S->next_ord; }
    pid_t pending_p = 0;
    int pending_st = 0;
    while (*alive) {
        if (!S->running_pid && !pending_p) {
            pid_t nxt = serial_pick(S);
            if (!nxt) {
                int any = 0, kernel_blocked = 0, have_sleeper = 0, kernel_waiting = 0;
                unsigned long long earliest = ~0ULL;
                unsigned long long earliest_poll = ~0ULL;
                for (int i = 0; i < DS_MAX_PROCS; i++) {
                    ds_proc *p = &S->procs[i];
                    if (!p->used) continue;
                    any = 1;
                    if (p->state == PS_PARKED && p->park_reason == PARK_SLEEP) {
                        if (p->sleep_until < earliest) earliest = p->sleep_until;
                        have_sleeper = 1;
                    } else if (p->state == PS_PARKED && p->park_reason == PARK_KERNEL) {
                        kernel_blocked = 1;
                        if (p->poll_armed) {
                            if (p->poll_deadline < earliest_poll)
                                earliest_poll = p->poll_deadline;
                        } else {
                            kernel_waiting = 1;
                        }
                    }
                }
                if (!any) break;
                /* Discrete-event time: jump to the earliest virtual sleep deadline only when
                 * no tracee is blocked in a kernel syscall (external world). While one is,
                 * wall time paces the run and the virtual clock stays put. */
                if (have_sleeper && !kernel_blocked) {
                    if (earliest > S->virt_ns) ds_time_advance(S, earliest - S->virt_ns);
                    continue;
                }
                /* A tracee woken by an expired virtual timeout is serviced before any
                 * other kernel completion, so the wake order never depends on wall time. */
                if (S->wake_pid) {
                    int st2 = 0;
                    for (int tries = 0; tries < 5000; tries++) {
                        pid_t p2 = waitpid(S->wake_pid, &st2, WNOHANG | DS_WALL);
                        if (p2 == S->wake_pid) { pending_p = p2; pending_st = st2; break; }
                        if (p2 < 0) break;
                        usleep(1000);
                    }
                    S->wake_pid = 0;
                }
                if (pending_p) { /* woke by timeout: keep the stop for the main loop */ }
                else {
                /* All tracees are parked on syscalls that the kernel owns (epoll_wait,
                 * connect, ...).  Wait for one of them to complete instead of declaring a
                 * scheduler deadlock: the kernel re-readies the tracee when its fd/timer
                 * becomes ready. */
                unsigned long long next_deadline = earliest;
                if (earliest_poll < next_deadline) next_deadline = earliest_poll;
                /* Idle-jump gate: a timer deadline close to the virtual now (<= 1 s) is
                 * expired on the virtual clock after a short wall wait, as before. A far
                 * deadline (a runtime's 30-minute netpoller epoll, an infinite wait) is an
                 * event-loop wait on the external world: give the kernel real time to
                 * deliver the event instead of jumping the clock to the deadline at once
                 * (that jump is what made Go's/MinIO's and BEAM's epoll loops spin). */
                int tries_max = 5000;
                if (next_deadline != ~0ULL && next_deadline <= S->virt_ns + 1000000000ULL)
                    tries_max = 50;
                for (int waited = 0; waited < tries_max; ) {
                    int st2 = 0;
                    pid_t p2 = serial_parked_stop(S, &st2);
                    if (p2 > 0) { pending_p = p2; pending_st = st2; break; }
                    if (waited >= 1) {
                        p2 = serial_parked_any(S, &st2);
                        if (p2 > 0) { pending_p = p2; pending_st = st2; break; }
                    }
                    pid_t cand = serial_parked_cand(S);
                    if (!cand) break;
                    int step = tries_max - waited;
                    if (step > 2) step = 2;
                    pid_t w = ds_wait_pid_ms(cand, &st2, step);
                    if (w == cand) { pending_p = w; pending_st = st2; break; }
                    if (w < 0) break;
                    waited += step;
                }
                if (!pending_p && next_deadline != ~0ULL) {
                    if (next_deadline > S->virt_ns) ds_time_advance(S, next_deadline - S->virt_ns);
                    continue;
                }
                if (!pending_p) {
                    int still = 0;
                    for (int i = 0; i < DS_MAX_PROCS; i++) if (S->procs[i].used) still = 1;
                    if (still) tr_note(&S->tr, "seed-event sched.deadlock at=%ld", S->sched_pt);
                    if (still)
                        for (int i = 0; i < DS_MAX_PROCS; i++) {
                            ds_proc *q = &S->procs[i];
                            if (!q->used) continue;
                            tr_note(&S->tr, "seed-event deadlock-proc ord=%d pid=%d state=%d reason=%d nr=%ld seq=%llu poll=%d",
                                    q->ord, (int)q->pid, q->state, q->park_reason, q->nr, q->seq, q->poll_armed);
                        }
                    if (still && getenv("WB_DBG"))
                        for (int i = 0; i < DS_MAX_PROCS; i++) {
                            ds_proc *q = &S->procs[i];
                            if (!q->used) continue;
                            fprintf(stderr, "[dbg] deadlock ord=%d pid=%d state=%d reason=%d nr=%ld seq=%llu poll=%d\n",
                                    q->ord, (int)q->pid, q->state, q->park_reason, q->nr, q->seq, q->poll_armed);
                        }
                    break;
                }
                }
            } else {
                ds_proc *ps = proc_find(S, nxt);
                ps->state = PS_RUNNING;
                S->last_ord = ps->ord;
                S->running_pid = nxt;
                if (!ps->pending_stop)
                    ds_ptrace(DS_PTRACE_SYSCALL, nxt, NULL, NULL);
            }
        }
        int st;
        pid_t p = 0;
        if (pending_p) {
            p = pending_p; st = pending_st; pending_p = 0; pending_st = 0;
        } else {
            pid_t rp = S->running_pid;
            p = ds_wait_pid_ms(rp, &st, 1000);   /* block up to 1 s; 0 = still running */
        }
        if (p == 0) {
            ds_proc *rp = proc_find(S, S->running_pid);
            if (rp) { rp->state = PS_PARKED; rp->park_reason = PARK_KERNEL; }
            S->running_pid = 0;
            continue;
        }
        if (p < 0) break;
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            ds_proc *ps = proc_find(S, p);
            if (ps) { remember_dead(S, p, ps->ord, st); ps->used = 0; ps->state = PS_GONE; }
            if (p == child) {
                serial_kill_rest(S, p);
                S->root_exited = 1;
                S->root_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
                *alive = 0;
                break;
            }
            if (p == S->running_pid) S->running_pid = 0;
            int any = 0;
            for (int i = 0; i < DS_MAX_PROCS; i++) if (S->procs[i].used) any = 1;
            if (!any) *alive = 0;
            continue;
        }
        if (!WIFSTOPPED(st)) continue;
        int sig = WSTOPSIG(st);
        int ev = st >> 16;
        ds_proc *ps = proc_find(S, p);
        if (!ps) {
            ps = proc_add(S, p);
            if (ps) {
                ps->state = PS_READY;
                if (!ps->ord) ps->ord = ++S->next_ord;
                ds_ptrace(DS_PTRACE_SETOPTIONS, p, NULL, (void *)opts);
            }
            continue;
        }
        if (ps->pending_stop) {
            ps->pending_stop = 0;
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
            continue;
        }
        if (p != S->running_pid) { S->running_pid = p; ps->state = PS_RUNNING; }
        if (sig == (SIGTRAP | 0x80)) {
            int was_in = ps->in_sys;
            handle_stop(S, ps);
            if (S->cfg.max_events > 0 && (long)S->seq >= S->cfg.max_events) {
                S->stop_reason = 1;
                kill(child, SIGKILL);
                *alive = 0;
                break;
            }
            if (!was_in) {
                /* exit_group is the process end for a multithreaded serial trace: the
                 * other threads are parked in ptrace stops, so releasing them and letting
                 * the group exit drain is unreliable. Record the exit status and stop. */
                if (ps->nr == 231 /*exit_group*/) {
                    for (int i = 0; i < DS_MAX_PROCS; i++) {
                        ds_proc *q = &S->procs[i];
                        if (!q->used || q->pid == p || q->tgid != ps->tgid) continue;
                        pid_t kq = q->pid;
                        kill(kq, SIGKILL);
                        ds_ptrace(DS_PTRACE_CONT, kq, NULL, (void *)(long)SIGKILL);
                        int qst = 0;
                        for (int tries = 0; tries < 2000; tries++) {
                            pid_t r = waitpid(kq, &qst, WNOHANG | DS_WALL);
                            if (r == kq || r < 0) break;
                            usleep(1000);
                        }
                        q->used = 0;
                        q->state = PS_GONE;
                    }
                    if (p == child) {
                        serial_kill_rest(S, p);
                        S->root_exited = 1;
                        S->root_status = (int)(ps->args[0] & 0xff);
                        *alive = 0;
                        break;
                    }
                }
                if (ps->act == ACT_SLEEP) {
                    ps->state = PS_PARKED;
                    ps->park_reason = PARK_SLEEP;
                    S->running_pid = 0;
                    continue;
                }
                if (futex_would_block(ps, ps->args)) {
                    ps->state = PS_PARKED;
                    ps->park_reason = PARK_FUTEX;
                    S->running_pid = 0;
                    continue;
                }
                ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
                /* An event-loop poll can block on the external world: park it now
                 * instead of racing the poll timeout, so whether a virtual sleeper
                 * wakes next never depends on wall-clock timing. */
                if (ds_is_blocking_syscall(ps->nr) && !syscall_never_blocks(ps)) {
                    ps->state = PS_PARKED;
                    ps->park_reason = PARK_KERNEL;
                    S->running_pid = 0;
                    continue;
                }
            } else {
                S->sched_pt++;
                long actor = plan_pick_actor(S, S->sched_pt);
                if (actor > 0 && actor != ps->ord) {
                    ps->state = PS_READY;
                    S->running_pid = 0;
                    S->forced_actor = (int)actor;
                    tr_note(&S->tr, "seed-event sched.pick at=%ld actor=%ld seq=%llu",
                            S->sched_pt, actor, S->seq);
                } else {
                    ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
                }
            }
        } else if (sig == SIGTRAP && ev == DS_PTRACE_EVENT_EXEC) {
            patch_at_random(p, S->cfg.seed, ps->ord);
            if (S->cfg.virtclock && !ps->vdso_tried) {
                ps->vdso_tried = 1;
                patch_vdso(p);
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGTRAP && (ev == DS_PTRACE_EVENT_FORK || ev == DS_PTRACE_EVENT_VFORK || ev == DS_PTRACE_EVENT_CLONE)) {
            unsigned long msg = 0;
            if (ds_ptrace(DS_PTRACE_GETEVENTMSG, p, NULL, &msg) == 0 && msg > 0 && !proc_find(S, (pid_t)msg)) {
                ds_proc *cp = proc_add(S, (pid_t)msg);
                if (cp) {
                    cp->state = PS_READY;
                    if (!cp->ord) cp->ord = ++S->next_ord;
                    cp->pending_stop = 1;
                    ds_ptrace(DS_PTRACE_SETOPTIONS, (pid_t)msg, NULL, (void *)opts);
                }
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGSTOP || sig == SIGTRAP) {
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGURG && ps->poll_woke) {
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);   /* virtual epoll timeout wake */
        } else {
            unsigned char si[128];
            memset(si, 0, sizeof si);
            if (ds_ptrace(0x4202 /*PTRACE_GETSIGINFO*/, p, NULL, si) == 0) {
                /* x86_64 siginfo preamble is 4 ints (si_signo, si_errno, si_code, pad0) */
                int spid = 0;
                memcpy(&spid, si + 16, sizeof(int));
                int repl = 0;
                if (sig == SIGCHLD) {
                    int o = ord_for_real(S, (pid_t)spid);
                    if (o) repl = o;
                } else if (spid > 0) {
                    repl = sig_sender_take(S, p);
                }
                if (repl) {
                    memcpy(si + 16, &repl, sizeof(int));
                    ds_ptrace(0x4203 /*PTRACE_SETSIGINFO*/, p, NULL, si);
                }
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, (void *)(long)sig);
        }
    }
}

int ds_trace_run(char *const argv[], const ds_cfg *cfg, ds_result *res) {
    ds_state_t *S = (ds_state_t *)calloc(1, sizeof(ds_state_t));
    if (!S) return -1;
    S->cfg = *cfg;
    S->virt_ns = (unsigned long long)cfg->virt_epoch_sec * 1000000000ULL;
    tq_init(&S->tq, S->virt_ns);
    ds_state = cfg->seed ? cfg->seed : 0x9e3779b97f4a7c15ULL;
    S->plan_n = cfg->plan_n;
    if (S->plan_n > DS_MAX_PLAN) S->plan_n = DS_MAX_PLAN;
    if (cfg->plan && S->plan_n > 0) memcpy(S->plan, cfg->plan, (size_t)S->plan_n * sizeof(ds_plan_ev));
    for (int i = 0; i < S->plan_n; i++) { S->plan[i].fired = 0; S->plan[i].fired_at = 0; }
    unsigned long long phash = cfg->plan_hash;
    if (!phash) phash = ds_plan_hash(S->plan, S->plan_n, cfg->seed);
    tr_open(&S->tr, cfg->trace_path, cfg->seed, phash, cfg->follow);

    pid_t child = fork();
    if (child < 0) { free(S); return -1; }
    if (child == 0) {
        syscall(135 /*personality*/, 0x0040000UL /*ADDR_NO_RANDOMIZE*/);
        ds_ptrace(DS_PTRACE_TRACEME, 0, NULL, NULL);
        kill(getpid(), SIGSTOP);
        execvp(argv[0], argv);
        _exit(127);
    }
    S->root = child;
    proc_add(S, child);
    int st;
    if (waitpid(child, &st, 0) < 0) { free(S); return -1; }
    long opts = DS_O_TRACESYSGOOD | DS_O_TRACEEXEC;
    if (cfg->follow) opts |= DS_O_TRACEFORK | DS_O_TRACEVFORK | DS_O_TRACECLONE;
    ds_ptrace(DS_PTRACE_SETOPTIONS, child, NULL, (void *)opts);
    int alive = 1;
    if (cfg->serial && cfg->follow) {
        serial_run(S, child, opts, &alive);
        goto done;
    }
    ds_ptrace(DS_PTRACE_SYSCALL, child, NULL, NULL);

    while (alive) {
        pid_t p = waitpid(-1, &st, DS_WALL);
        if (p < 0) break;
        if (WIFEXITED(st) || WIFSIGNALED(st)) {
            ds_proc *ps = proc_find(S, p);
            if (ps) { remember_dead(S, p, ps->ord, st); ps->used = 0; }
            if (p == child) {
                S->root_exited = 1;
                if (WIFEXITED(st)) S->root_status = WEXITSTATUS(st);
                else S->root_status = 128 + WTERMSIG(st);
                if (!cfg->follow) alive = 0;
            }
            int any = 0;
            for (int i = 0; i < DS_MAX_PROCS; i++) if (S->procs[i].used) any = 1;
            if (!any) alive = 0;
            continue;
        }
        if (!WIFSTOPPED(st)) continue;
        int sig = WSTOPSIG(st);
        int ev = st >> 16;
        ds_proc *ps = proc_find(S, p);
        if (!ps) {
            ps = proc_add(S, p);
            if (ps) {
                ds_ptrace(DS_PTRACE_SETOPTIONS, p, NULL, (void *)opts);
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
            continue;
        }
        if (sig == (SIGTRAP | 0x80)) {
            handle_stop(S, ps);
            if (cfg->max_events > 0 && (long)S->seq >= cfg->max_events) {
                S->stop_reason = 1;
                kill(child, SIGKILL);
                alive = 0;
                break;
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGTRAP && ev == DS_PTRACE_EVENT_EXEC) {
            patch_at_random(p, cfg->seed, ps->ord);
            if (cfg->virtclock && !ps->vdso_tried) {
                ps->vdso_tried = 1;
                if (patch_vdso(p) == 0) S->tr.events += 0;
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGTRAP && (ev == DS_PTRACE_EVENT_FORK || ev == DS_PTRACE_EVENT_VFORK || ev == DS_PTRACE_EVENT_CLONE)) {
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else if (sig == SIGSTOP || sig == SIGTRAP) {
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, NULL);
        } else {
            unsigned char si[128];
            memset(si, 0, sizeof si);
            if (ds_ptrace(0x4202 /*PTRACE_GETSIGINFO*/, p, NULL, si) == 0) {
                /* x86_64 siginfo preamble is 4 ints (si_signo, si_errno, si_code, pad0) */
                int spid = 0;
                memcpy(&spid, si + 16, sizeof(int));
                int repl = 0;
                if (sig == SIGCHLD) {
                    int o = ord_for_real(S, (pid_t)spid);
                    if (o) repl = o;
                } else if (spid > 0) {
                    repl = sig_sender_take(S, p);
                }
                if (repl) {
                    memcpy(si + 16, &repl, sizeof(int));
                    ds_ptrace(0x4203 /*PTRACE_SETSIGINFO*/, p, NULL, si);
                }
            }
            ds_ptrace(DS_PTRACE_SYSCALL, p, NULL, (void *)(long)sig);
        }
    }
done:
    if (!S->root_exited) {
        /* killed because of max_events */
        int st2;
        waitpid(child, &st2, 0);
        S->root_status = 128 + SIGKILL;
    }
    tr_close(&S->tr, S->root_status);
    if (res) {
        res->hash = S->tr.hash;
        res->events = S->tr.events;
        res->exit_code = S->root_status;
        res->vdso_patched = 0;
    }
    free(S);
    return 0;
}

/* ---------- exported helpers for the fast (seccomp user-notif) tracer ---------- */
int ds_patch_vdso(pid_t pid) { return patch_vdso(pid); }
int ds_read_mem(pid_t pid, unsigned long addr, void *buf, size_t len) { return read_mem(pid, addr, buf, len); }
int ds_write_mem(pid_t pid, unsigned long addr, const void *buf, size_t len) { return write_mem(pid, addr, buf, len); }
unsigned long long ds_digest_mem(pid_t pid, unsigned long addr, size_t len) { return digest_mem(pid, addr, len); }
int ds_read_cstr(pid_t pid, unsigned long addr, char *out, size_t max) { return read_cstr(pid, addr, out, max); }

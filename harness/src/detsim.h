/* detsim harness — shared header for the ptrace-based recorder/injector.
 * Everything here is plain C built with FTLC (static executables, no shared libs).
 * No glibc multiarch headers are pulled in: ptrace is called via syscall(101, ...).
 */
#ifndef DETSIM_H
#define DETSIM_H

#include <stddef.h>
#include <stdio.h>
#include <sys/types.h>

/* Values >= 4 GiB are user-space pointers (stack/heap/mmap) on x86_64; trace
 * detail formatting normalizes them to `ptr` so environment/stack layout does
 * not change a same-seed trace hash. */
static inline int ds_ptr_like(unsigned long long v) {
    return v >= 0x100000000ULL;
}

/* x86_64 syscall numbers we name explicitly */
#define DS_NR_read              0
#define DS_NR_write             1
#define DS_NR_open              2
#define DS_NR_close             3
#define DS_NR_pwrite64          18
#define DS_NR_pread64           17
#define DS_NR_nanosleep         35
#define DS_NR_getpid            39
#define DS_NR_socket            41
#define DS_NR_connect           42
#define DS_NR_accept            43
#define DS_NR_sendto            44
#define DS_NR_recvfrom          45
#define DS_NR_sendmsg           46
#define DS_NR_recvmsg           47
#define DS_NR_bind              49
#define DS_NR_listen            50
#define DS_NR_socketpair        53
#define DS_NR_fork              57
#define DS_NR_vfork             58
#define DS_NR_clone3            435
#define DS_NR_shmget            29
#define DS_NR_shmat             30
#define DS_NR_shmctl            31
#define DS_NR_shmdt             67
#define DS_NR_getppid           110
#define DS_PTR_RET              0x100000000ULL
#define DS_NR_execve            59
#define DS_NR_exit              60
#define DS_NR_fsync             74
#define DS_NR_fdatasync         75
#define DS_NR_gettimeofday      96
#define DS_NR_ptrace            101
#define DS_NR_futex             202
#define DS_NR_gettid            186
#define DS_NR_clock_gettime     228
#define DS_NR_clock_getres      229
#define DS_NR_clock_nanosleep   230
#define DS_NR_exit_group        231
#define DS_NR_epoll_wait        232
#define DS_NR_epoll_pwait       281
#define DS_NR_openat            257
#define DS_NR_accept4           288
#define DS_NR_getrandom         318
#define DS_NR_time              201
#define DS_NR_unlink            87
#define DS_NR_unlinkat          263
#define DS_NR_fsync_range       277
#define DS_NR_munmap            11
#define DS_NR_mprotect          10
#define DS_NR_mmap              9
#define DS_NR_pause             34

/* ptrace request codes (x86_64) */
#define DS_PTRACE_CONT        7
#define DS_PTRACE_KILL        8
#define DS_PTRACE_GETREGS     12
#define DS_PTRACE_SETREGS     13
#define DS_PTRACE_DETACH      17
#define DS_PTRACE_SYSCALL     24
#define DS_PTRACE_SETOPTIONS  0x4200
#define DS_PTRACE_GETEVENTMSG 0x4201
#define DS_PTRACE_TRACEME     0
#define DS_PTRACE_PEEKDATA    2
#define DS_PTRACE_POKEDATA    5

#define DS_O_TRACESYSGOOD 0x00000001
#define DS_O_TRACEFORK    0x00000002
#define DS_O_TRACEVFORK   0x00000004
#define DS_O_TRACECLONE   0x00000008
#define DS_O_TRACEEXEC    0x00000010

#define DS_PTRACE_EVENT_FORK  1
#define DS_PTRACE_EVENT_VFORK 2
#define DS_PTRACE_EVENT_CLONE 3
#define DS_PTRACE_EVENT_EXEC  4

#define DS_WALL 0x40000000

#define DS_AT_SYSINFO_EHDR 33
#define DS_ERANGE 34
#define DS_EIO 5
#define DS_ENOSPC 28
#define DS_EAGAIN 11
#define DS_EROFS 30
#define DS_ECONNRESET 104
#define DS_ETIMEDOUT 110

typedef struct {
    unsigned long long r15, r14, r13, r12, rbp, rbx, r11, r10, r9, r8;
    unsigned long long rax, rcx, rdx, rsi, rdi, orig_rax, rip, cs, eflags;
    unsigned long long rsp, ss, fs_base, gs_base, ds, es, fs, gs;
} ds_regs;

/* ---------- unified first-class seed ("detsim-seed v1") ----------
 * A seed is an ordered list of events, one per line:
 *
 *   # detsim-seed v1 seed=<n>
 *   clock.jump  at=7   ms=5000
 *   disk.errno  at=10  errno=EIO ops=15 count=1
 *   net.loss    at=1   pct=25
 *   net.delay   at=1   ms=5
 *   sched.pick  at=3   actor=2
 *   effect.<x>  at=4   value=<v>
 *
 * Canonical form = "seed=<n>\n" + event lines sorted by (at, canonical line),
 * hashed with FNV-1a 64. See src/detsim_seed.py for the Python twin.
 */
#define DS_MAX_PLAN 256
#define DS_SEED_FORMAT "detsim-seed v1"

typedef enum {
    DS_PEV_CLOCK_JUMP = 1,
    DS_PEV_DISK_ERRNO,
    DS_PEV_NET_LOSS,
    DS_PEV_NET_DELAY,
    DS_PEV_SCHED_PICK,
    DS_PEV_EFFECT,
    DS_PEV_PROC_KILL,
    DS_PEV_PROC_PAUSE,
    DS_PEV_UNKNOWN
} ds_pev_kind;

typedef struct {
    ds_pev_kind kind;
    char op[40];
    long at;
    long err, ops, count;   /* disk.errno: errno number, op mask, fire limit (0 = unlimited) */
    long ms;                /* clock.jump / net.delay */
    long pct;               /* net.loss / disk.errno probability (0 = always) */
    long until;             /* window end: active for at <= seq < until (0 = open) */
    long signal;            /* proc.kill signal number (0 = SIGKILL) */
    char path[96];          /* disk.errno path filter (glob), empty = any */
    int actor;              /* sched.pick / proc.* (tracee ordinal) */
    char value[64];         /* effect.* response value */
    int fired;              /* runtime: fired / active / fire count */
    long fired_at;          /* runtime: trace event index where it fired */
} ds_plan_ev;

int ds_plan_load_file(const char *path, ds_plan_ev *evs, int max, int *n_out,
                      unsigned long long *seed_out, unsigned long long *hash_out);
unsigned long long ds_plan_hash(const ds_plan_ev *evs, int n, unsigned long long seed);
int ds_plan_canonical_line(const ds_plan_ev *e, char *buf, size_t cap);
int ds_plan_has_kind(const ds_plan_ev *evs, int n, ds_pev_kind kind);

typedef struct {
    const char *trace_path;    /* NULL = do not write a trace file */
    unsigned long long seed;
    int virtclock;             /* virtualize clock_gettime/gettimeofday/time/getrandom + skip sleeps */
    long virt_epoch_sec;       /* default 1700000000 */
    long virt_step_ns;         /* per clock read, default 1000000 (1 ms) */

    /* fault / schedule / clock plan (the seed's event list) */
    const ds_plan_ev *plan;
    int plan_n;
    unsigned long long plan_hash;
    int serial;                /* serialise tracees: one runs at a time, sched.pick decides who */
    int follow;                /* trace fork/clone/vfork children too */
    long max_events;           /* 0 = unlimited; stop tracing (kill root) after this many entries */
} ds_cfg;

typedef struct {
    unsigned long long hash;
    unsigned long long events;
    int exit_code;             /* child's exit status; 128+sig if signalled */
    int vdso_patched;
} ds_result;

void ds_cfg_init(ds_cfg *c);
int  ds_trace_run(char *const argv[], const ds_cfg *cfg, ds_result *res);

/* engine helpers exported for tools */
unsigned long long ds_fnv1a(unsigned long long h, const void *p, size_t n);
const char *ds_syscall_name(long nr);
long ds_str_to_errno(const char *s);

/* stdio-free-ish helpers used by tools */
int ds_parse_u64(const char *s, unsigned long long *out);

/* engine helpers shared with the fast (seccomp user-notif) tracer */
int ds_patch_vdso(pid_t pid);
int ds_read_mem(pid_t pid, unsigned long addr, void *buf, size_t len);
int ds_write_mem(pid_t pid, unsigned long addr, const void *buf, size_t len);
unsigned long long ds_digest_mem(pid_t pid, unsigned long addr, size_t len);
int ds_read_cstr(pid_t pid, unsigned long addr, char *out, size_t max);

#endif

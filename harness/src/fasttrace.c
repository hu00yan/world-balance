/* fasttrace.c — low-overhead recorder for unmodified binaries using a seccomp
 * user-notification filter (SECCOMP_RET_USER_NOTIF) instead of per-syscall
 * ptrace stops. Emits the same `seq|name|detail|ret` trace format as
 * tracesample; virtualizes clock/getrandom/nanosleep by answering the
 * notification directly (syscall never runs).
 *
 * The vDSO clock_gettime/gettimeofday/time fast path is patched once at exec
 * (brief ptrace stop, then detach) so time reads reach the seccomp filter.
 *
 * usage:
 *   fasttrace --trace FILE [--seed N] [--no-virtclock] [--quiet] -- cmd args...
 */
#include "detsim.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---------- seccomp ABI (hand-declared; raw syscalls) ---------- */
#define SECCOMP_SET_MODE_FILTER 1
#define SECCOMP_FILTER_FLAG_NEW_LISTENER 8

struct seccomp_data_ {
    int nr;
    unsigned int arch;
    unsigned long long instruction_pointer;
    unsigned long long args[6];
};
struct seccomp_notif {
    unsigned long long id;
    unsigned int pid;
    unsigned int flags;
    struct seccomp_data_ data;
};
struct seccomp_notif_resp {
    unsigned long long id;
    long long val;
    int error;
    unsigned int flags;
};
struct sock_filter_ {
    unsigned short code;
    unsigned char jt;
    unsigned char jf;
    unsigned int k;
};
struct sock_fprog_ {
    unsigned short len;
    struct sock_filter_ *filter;
};

#define SECCOMP_RET_ALLOW 0x7fff0000U
#define SECCOMP_RET_USER_NOTIF 0x7fc00000U
#define SECCOMP_USER_NOTIF_FLAG_CONTINUE 1U
#define IOCTL_NOTIF_RECV 0xc0502100UL
#define IOCTL_NOTIF_SEND 0xc0182101UL
#define IOCTL_NOTIF_ID_VALID 0x40082102UL

static long ioctl_raw(unsigned long req, int fd, void *arg) {
    return syscall(16 /*ioctl*/, (long)fd, (long)req, (long)arg, 0, 0, 0);
}

/* ---------- trace writer (same format as tracesample) ---------- */
static FILE *g_trace = NULL;
static unsigned long long g_hash = 0xcbf29ce484222325ULL;
static unsigned long long g_events = 0;

static void tr_event(const char *name, const char *detail, const char *ret) {
    char line[640];
    int n = snprintf(line, sizeof line, "%llu|%s|%s|%s\n", g_events + 1, name, detail, ret);
    if (n < 0) return;
    if (n >= (int)sizeof line) n = (int)sizeof line - 1;
    g_events++;
    g_hash = ds_fnv1a(g_hash, line, (size_t)n);
    if (g_trace) fwrite(line, 1, (size_t)n, g_trace);
}

static unsigned long long g_prng = 1;
static unsigned long long prng_next(void) {
    unsigned long long z = (g_prng += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

/* ---------- filter ---------- */
static struct sock_filter_ g_filter[128];
static struct sock_fprog_ g_prog;

static void add_filter(unsigned short code, unsigned char jt, unsigned char jf, unsigned int k) {
    int i = g_prog.len++;
    g_filter[i].code = code; g_filter[i].jt = jt; g_filter[i].jf = jf; g_filter[i].k = k;
}

static int install_filter(void) {
    g_prog.len = 0;
    g_prog.filter = g_filter;
    add_filter(0x20, 0, 0, 4);                       /* ld [4] arch */
    add_filter(0x15, 1, 0, 0xc000003eU);             /* jeq AUDIT_ARCH_X86_64 -> skip allow */
    add_filter(0x06, 0, 0, SECCOMP_RET_ALLOW);
    add_filter(0x20, 0, 0, 0);                       /* ld [0] nr */
    static const int nrs[] = {
        DS_NR_read, DS_NR_write, DS_NR_open, DS_NR_close, DS_NR_pwrite64, DS_NR_pread64,
        DS_NR_openat, DS_NR_clock_gettime, DS_NR_gettimeofday, DS_NR_time, DS_NR_getrandom,
        DS_NR_nanosleep, DS_NR_clock_nanosleep, DS_NR_pause, DS_NR_socketpair, DS_NR_sendto,
        DS_NR_recvfrom, DS_NR_connect, DS_NR_bind, DS_NR_listen,
        DS_NR_accept, DS_NR_accept4, DS_NR_fsync, DS_NR_fdatasync, DS_NR_fsync_range,
        DS_NR_futex, DS_NR_epoll_wait, DS_NR_epoll_pwait, DS_NR_socket, DS_NR_unlink, DS_NR_unlinkat
    };
    for (size_t i = 0; i < sizeof(nrs) / sizeof(nrs[0]); i++) {
        add_filter(0x15, 0, 1, (unsigned int)nrs[i]);   /* jeq nr: next (notif), else skip */
        add_filter(0x06, 0, 0, SECCOMP_RET_USER_NOTIF);
    }
    add_filter(0x06, 0, 0, SECCOMP_RET_ALLOW);
    syscall(157 /*prctl*/, 38 /*PR_SET_NO_NEW_PRIVS*/, 1, 0, 0, 0, 0);
    return (int)syscall(317 /*seccomp*/, SECCOMP_SET_MODE_FILTER,
                        SECCOMP_FILTER_FLAG_NEW_LISTENER, (long)&g_prog, 0, 0);
}

/* ---------- fd passing (raw syscalls; FTLC libc's msg structs are not used) ---------- */
struct ds_iov_ { void *base; size_t len; };
struct ds_msghdr_ {
    void *name; unsigned int namelen; unsigned int pad0;
    struct ds_iov_ *iov; unsigned long long iovlen;
    void *control; unsigned long long controllen;
    unsigned int flags; unsigned int pad1;
};

static int send_fd(int sock, int fd) {
    char byte = 'x';
    char cbuf[64];
    memset(cbuf, 0, sizeof cbuf);
    struct ds_iov_ iov = {&byte, 1};
    struct ds_msghdr_ mh;
    memset(&mh, 0, sizeof mh);
    mh.iov = &iov; mh.iovlen = 1;
    mh.control = cbuf; mh.controllen = 24; /* CMSG_SPACE(4) */
    /* cmsghdr: size_t len; int level; int type; then data */
    unsigned long long clen = 20;
    memcpy(cbuf, &clen, 8);
    int lvl = 1, typ = 1;
    memcpy(cbuf + 8, &lvl, 4);
    memcpy(cbuf + 12, &typ, 4);
    memcpy(cbuf + 16, &fd, 4);
    return (int)syscall(46 /*sendmsg*/, (long)sock, (long)&mh, 0, 0, 0, 0);
}

static int recv_fd(int sock) {
    char byte = 0;
    char cbuf[64];
    memset(cbuf, 0, sizeof cbuf);
    struct ds_iov_ iov = {&byte, 1};
    struct ds_msghdr_ mh;
    memset(&mh, 0, sizeof mh);
    mh.iov = &iov; mh.iovlen = 1;
    mh.control = cbuf; mh.controllen = 24; /* CMSG_SPACE(4) */
    if ((long)syscall(47 /*recvmsg*/, (long)sock, (long)&mh, 0, 0, 0, 0) < 0) return -1;
    unsigned long long clen = 0;
    memcpy(&clen, cbuf, 8);
    int fd = -1;
    if (clen >= 20) memcpy(&fd, cbuf + 16, 4);
    return fd;
}

/* ---------- virtual time ---------- */
static unsigned long long g_virt_ns = 0;
static long g_step_ns = 1000000L;

static void det_cat(char *d, size_t cap, const char *fmt, ...) {
    size_t n = strlen(d);
    if (n + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(d + n, cap - n, fmt, ap);
    va_end(ap);
}

static const char *det_ptrword(unsigned long long v) { return v ? "ptr" : "null"; }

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

static void handle_notif(int lfd, struct seccomp_notif *req, int virtclock, pid_t *last_pid) {
    struct seccomp_notif_resp resp;
    memset(&resp, 0, sizeof resp);
    resp.id = req->id;
    pid_t pid = (pid_t)req->pid;
    long nr = req->data.nr;
    const unsigned long long *a = req->data.args;
    char det[384];
    det[0] = 0;
    int emulated = 0;
    long long ret = 0;
    int is_time = 0;

    if (virtclock) {
        if (nr == DS_NR_clock_gettime) {
            emulated = 1;
            long long ns = (long long)g_virt_ns;
            g_virt_ns += (unsigned long long)g_step_ns;
            long ts[2];
            ts[0] = ns / 1000000000LL; ts[1] = ns % 1000000000LL;
            if (ds_write_mem(pid, a[1], ts, 16) != 0) { resp.error = -14; }
            ret = 0;
            det_cat(det, sizeof det, "clk=%llu ts=%lld.%09ld", a[0], (long long)ts[0], ts[1]);
            is_time = 1;
        } else if (nr == DS_NR_gettimeofday) {
            emulated = 1;
            long long ns = (long long)g_virt_ns;
            g_virt_ns += (unsigned long long)g_step_ns;
            long tv[2];
            tv[0] = ns / 1000000000LL; tv[1] = (ns % 1000000000LL) / 1000;
            if (a[0] && ds_write_mem(pid, a[0], tv, 16) != 0) { resp.error = -14; }
            ret = 0;
            det_cat(det, sizeof det, "tv=%lld.%06ld", (long long)tv[0], tv[1]);
            is_time = 1;
        } else if (nr == DS_NR_time) {
            emulated = 1;
            long long ns = (long long)g_virt_ns;
            g_virt_ns += (unsigned long long)g_step_ns;
            ret = ns / 1000000000LL;
            if (a[0]) { long t = (long)ret; ds_write_mem(pid, a[0], &t, 8); }
            det_cat(det, sizeof det, "t=%lld", ret);
            is_time = 1;
        } else if (nr == DS_NR_getrandom) {
            emulated = 1;
            unsigned long len = a[1];
            if (len > 4096) len = 4096;
            unsigned char buf[4096];
            for (unsigned long i = 0; i < len; i++) buf[i] = (unsigned char)(prng_next() & 0xff);
            if (ds_write_mem(pid, a[0], buf, len) != 0) { resp.error = -14; }
            ret = (long long)len;
            unsigned long long h = ds_fnv1a(0xcbf29ce484222325ULL, buf, len);
            det_cat(det, sizeof det, "len=%llu flags=%llu data=%016llx", a[1], a[2], h);
            is_time = 1;
        } else if (nr == DS_NR_nanosleep || nr == DS_NR_clock_nanosleep || nr == DS_NR_pause) {
            emulated = 1;
            ret = 0;
            det_cat(det, sizeof det, "a0=%llu a1=%llu a2=%llu", a[0], a[1], a[2]);
            if (nr == DS_NR_nanosleep) {
                /* first arg is a timespec pointer; normalize it */
                det[0] = 0;
                det_cat(det, sizeof det, "a0=%s a1=%llu a2=%llu", det_ptrword(a[0]), a[1], a[2]);
            }
            is_time = 1;
        }
    }

    if (!is_time) {
        char tmp[160], trp[160];
        if (nr == DS_NR_read || nr == DS_NR_pread64) det_cat(det, sizeof det, "fd=%lld cnt=%llu", (long long)a[0], a[2]);
        else if (nr == DS_NR_write || nr == DS_NR_pwrite64) {
            size_t len = a[2] > 4096 ? 4096 : (size_t)a[2];
            unsigned long long d = ds_digest_mem(pid, a[1], len);
            det_cat(det, sizeof det, "fd=%lld cnt=%llu data=%016llx", (long long)a[0], a[2], d);
        } else if (nr == DS_NR_open) {
            ds_read_cstr(pid, a[0], tmp, sizeof tmp);
            det_cat(det, sizeof det, "path=%s flags=%llu", det_trace_path(tmp, trp, sizeof trp), a[1]);
        } else if (nr == DS_NR_openat) {
            ds_read_cstr(pid, a[1], tmp, sizeof tmp);
            det_cat(det, sizeof det, "dirfd=%lld path=%s flags=%llu", (long long)a[0], det_trace_path(tmp, trp, sizeof trp), a[2]);
        } else if (nr == DS_NR_execve) {
            ds_read_cstr(pid, a[0], tmp, sizeof tmp);
            det_cat(det, sizeof det, "path=%s", det_trace_path(tmp, trp, sizeof trp));
        } else if (nr == DS_NR_sendto) {
            size_t len = a[2] > 4096 ? 4096 : (size_t)a[2];
            unsigned long long d = ds_digest_mem(pid, a[1], len);
            det_cat(det, sizeof det, "fd=%lld len=%llu data=%016llx", (long long)a[0], a[2], d);
        } else if (nr == DS_NR_recvfrom) {
            det_cat(det, sizeof det, "fd=%lld cnt=%llu", (long long)a[0], a[2]);
        } else if (nr == DS_NR_close) {
            det_cat(det, sizeof det, "fd=%lld", (long long)a[0]);
        } else {
            int first = 1;
            for (int i = 0; i < 4; i++) det_cat_a(det, sizeof det, i, a[i], &first);
        }
    }

    char rets[32];
    if (emulated) {
        if (resp.error == 0) resp.val = ret;
        else resp.val = 0;
        snprintf(rets, sizeof rets, "%lld", resp.error ? (long long)resp.error : ret);
    } else {
        resp.flags = SECCOMP_USER_NOTIF_FLAG_CONTINUE;
        snprintf(rets, sizeof rets, "NA");
    }
    const char *nm = ds_syscall_name(nr);
    char nbuf[32];
    if (!nm) { snprintf(nbuf, sizeof nbuf, "sys_%ld", nr); nm = nbuf; }
    tr_event(nm, det, rets);
    ioctl_raw(IOCTL_NOTIF_SEND, lfd, &resp);
    if (last_pid) *last_pid = pid;
}

int main(int argc, char **argv) {
    const char *trace_path = NULL;
    unsigned long long seed = 1;
    int virtclock = 1, quiet = 0;
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { i++; break; }
        if (!strcmp(a, "--trace") && i + 1 < argc) trace_path = argv[++i];
        else if (!strcmp(a, "--seed") && i + 1 < argc) seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(a, "--no-virtclock")) virtclock = 0;
        else if (!strcmp(a, "--quiet")) quiet = 1;
        else { fprintf(stderr, "usage: fasttrace --trace FILE [--seed N] [--no-virtclock] [--quiet] -- cmd...\n"); return 2; }
    }
    if (i >= argc) { fprintf(stderr, "fasttrace: missing command\n"); return 2; }
    if (!trace_path) trace_path = "/dev/stdout";
    g_prng = seed ? seed : 0x9e3779b97f4a7c15ULL;
    g_virt_ns = 1700000000ULL * 1000000000ULL;

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) != 0) { perror("socketpair"); return 1; }

    pid_t child = fork();
    if (child == 0) {
        close(sv[1]);
        syscall(135 /*personality*/, 0x0040000UL);
        int lfd = install_filter();
        if (lfd < 0) { _exit(126); }
        if (send_fd(sv[0], lfd) != 1) _exit(125);
        if (virtclock) {
            if (syscall(101, 0 /*PTRACE_TRACEME*/, 0, 0, 0, 0, 0) != 0) _exit(124);
            kill(getpid(), SIGSTOP);
        }
        execvp(argv[i], &argv[i]);
        _exit(127);
    }
    close(sv[0]);
    if (getenv("FASTTRACE_DEBUG")) {
        struct { int fd; short ev; short rev; } pfd = {sv[1], 1, 0};
        long pr = syscall(7 /*poll*/, (long)&pfd, 1, 1500, 0, 0, 0);
        fprintf(stderr, "[parent] poll(%d) = %ld rev=%d\n", sv[1], pr, pfd.rev);
        if (pr <= 0) {
            int wst = 0; pid_t w = waitpid(child, &wst, WNOHANG);
            fprintf(stderr, "[parent] child wait=%d st=%x exited=%d code=%d sig=%d\n",
                    (int)w, wst, WIFEXITED(wst), WIFEXITED(wst) ? WEXITSTATUS(wst) : -1,
                    WIFSIGNALED(wst) ? WTERMSIG(wst) : -1);
        }
    }
    int lfd = recv_fd(sv[1]);
    close(sv[1]);
    if (getenv("FASTTRACE_DEBUG")) fprintf(stderr, "[parent] lfd=%d\n", lfd);
    if (lfd < 0) { fprintf(stderr, "fasttrace: no listener fd\n"); return 1; }

    /* children stop before exec so we can patch the vDSO, then we detach */
    int st;
    waitpid(child, &st, 0);
    if (getenv("FASTTRACE_DEBUG")) fprintf(stderr, "[parent] child stop st=%x\n", st);
    if (virtclock) {
        syscall(101, 0x4200 /*SETOPTIONS*/, child, 0, 0x11 /*TRACESYSGOOD|TRACEEXEC*/, 0, 0);
        syscall(101, 24 /*SYSCALL*/, child, 0, 0, 0, 0);
        for (;;) {
            pid_t p = waitpid(child, &st, 0);
            if (getenv("FASTTRACE_DEBUG")) fprintf(stderr, "[parent] wait=%d st=%x ev=%d sig=%d\n", (int)p, st, st >> 16, (st >> 8) & 0xff);
            if (p < 0) break;
            if (WIFEXITED(st) || WIFSIGNALED(st)) break;
            if (WIFSTOPPED(st) && (st >> 16) == 4 /*PTRACE_EVENT_EXEC*/) {
                int pr = ds_patch_vdso(child);
                if (getenv("FASTTRACE_DEBUG")) fprintf(stderr, "[parent] exec stop, vdso patch=%d\n", pr);
                break;
            }
            if (WIFSTOPPED(st) && ((st >> 8) & 0xff) == (SIGTRAP | 0x80)) {
                syscall(101, 24, child, 0, 0, 0, 0);
                continue;
            }
            syscall(101, 24, child, 0, 0, 0, 0);
        }
        syscall(101, 17 /*DETACH*/, child, 0, 0, 0, 0);
    } else {
        syscall(101, 7 /*CONT*/, child, 0, 0, 0, 0);
    }

    g_trace = fopen(trace_path, "w");
    if (g_trace) fprintf(g_trace, "# detsim-trace v1 seed=%llu plan=%016llx engine=seccomp_notif\n",
                         seed, ds_plan_hash(NULL, 0, seed));

    fcntl(lfd, F_SETFL, O_NONBLOCK);
    if (getenv("FASTTRACE_DEBUG")) fprintf(stderr, "[parent] entering supervisor loop\n");
    int exit_code = 0;
    long loopn = 0;
    for (;;) {
        if (getenv("FASTTRACE_DEBUG") && (++loopn % 100000) == 0) fprintf(stderr, "[parent] loop %ld\n", loopn);
        struct seccomp_notif req;
        memset(&req, 0, sizeof req);
        long r = ioctl_raw(IOCTL_NOTIF_RECV, lfd, &req);
        if (r == 0) {
            handle_notif(lfd, &req, virtclock, NULL);
            continue;
        }
        if (errno == EINTR || errno == EAGAIN) {
            int cst = 0;
            pid_t w = waitpid(child, &cst, WNOHANG);
            if (w == child) {
                if (WIFEXITED(cst)) exit_code = WEXITSTATUS(cst);
                else exit_code = 128 + WTERMSIG(cst);
                /* drain any pending notifications */
                for (;;) {
                    memset(&req, 0, sizeof req);
                    if (ioctl_raw(IOCTL_NOTIF_RECV, lfd, &req) != 0) break;
                    handle_notif(lfd, &req, virtclock, NULL);
                }
                break;
            }
            continue;
        }
        break;
    }
    if (g_trace) {
        fprintf(g_trace, "# hash=%016llx events=%llu exit=%d\n", g_hash, g_events, exit_code);
        fclose(g_trace);
    }
    if (!quiet) printf("HASH %016llx events=%llu exit=%d\n", g_hash, g_events, exit_code);
    return exit_code;
}

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/random.h>
#include <stddef.h>
#include "btfcgt.h"

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;

#define NR_BPF 321
#define BPF_MAP_CREATE_CMD 0
#define BPF_PROG_LOAD_CMD 5
#define BPF_BTF_LOAD_CMD 18
#define BPF_LINK_CREATE_CMD 28

#define BPF_PROG_TYPE_TRACING 26
#define BPF_MODIFY_RETURN 26

struct bpf_insn { u8 code; u8 dst:4; u8 src:4; int16_t off; int32_t imm; };
struct bpf_func_info { u32 insn_off; u32 type_id; };

union attr {
    struct {
        u32 prog_type, insn_cnt;
        u64 insns, license;
        u32 log_level, log_size;
        u64 log_buf;
        u32 kern_version, prog_flags;
        char prog_name[16];
        u32 prog_ifindex;
        u32 expected_attach_type;
        u32 prog_btf_fd;
        u32 func_info_rec_size;
        u64 func_info;
        u32 func_info_cnt;
        u32 line_info_rec_size;
        u64 line_info;
        u32 line_info_cnt;
        u32 attach_btf_id;
        u32 attach_btf_obj_fd;
        u32 core_relo_cnt;
        u64 fd_array;
        u64 core_relos;
        u32 core_relo_rec_size;
        u32 log_true_size;
        u32 prog_token_fd;
    } prog;
    struct {
        u64 btf;
        u64 btf_log_buf;
        u32 btf_size;
        u32 btf_log_size;
        u32 btf_log_level;
        u32 btf_log_true_size;
        u32 btf_flags;
    } btf;
    struct {
        u32 prog_fd;
        u32 target_fd;
        u32 attach_type;
        u32 flags;
    } link;
    char pad[256];
};

static int bpf_sys(int cmd, union attr *a, unsigned sz) {
    return (int)syscall(NR_BPF, cmd, a, sz);
}

static inline u64 rdtsc(void){ u32 a,d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return ((u64)d<<32)|a; }

/* ---------- minimal BTF parser for vmlinux: find type id of FUNC by name ---------- */
static u8 *vtxt; static u32 vsize;

static u32 btf_find_func(const char *name) {
    if (!vtxt) return 0;
    u32 hdr_len = *(u32*)(vtxt + 4);
    u32 type_off = *(u32*)(vtxt + 8);
    u32 type_len = *(u32*)(vtxt + 12);
    u32 str_off  = *(u32*)(vtxt + 16);
    const u8 *types = vtxt + hdr_len + type_off;
    const char *strs = (const char*)(vtxt + hdr_len + str_off);
    u32 off = 0, id = 1;
    while (off < type_len) {
        u32 name_off = *(u32*)(types + off);
        u32 info = *(u32*)(types + off + 4);
        u32 kind = (info >> 24) & 0x1f;
        u32 vlen = info & 0xffff;
        u32 tsize = 12;
        if (kind == 1) tsize += 4;              /* INT */
        else if (kind == 3) tsize += 12;        /* ARRAY */
        else if (kind == 4 || kind == 5) tsize += vlen * 12; /* STRUCT/UNION */
        else if (kind == 6) tsize += vlen * 8;  /* ENUM */
        else if (kind == 13) tsize += vlen * 8; /* FUNC_PROTO */
        else if (kind == 14) tsize += 4;        /* VAR */
        else if (kind == 15) tsize += vlen * 12;/* DATASEC */
        else if (kind == 17) tsize += 4;        /* DECL_TAG */
        else if (kind == 19) tsize += vlen * 12;/* ENUM64 */
        if (kind == 12) { /* FUNC */
            const char *nm = strs + name_off;
            if (name_off && strcmp(nm, name) == 0) return id;
        }
        off += tsize;
        id++;
    }
    return 0;
}

/* ---------- construct minimal program BTF: long hijack(pt_regs*) or long hijack() ---------- */
static u8 prog_btf_a[512], prog_btf_b[512];
static u32 make_prog_btf(u8 *buf, int nargs) {
    const char *strs = "\0long\0ctx\0hijack\0pt_regs\0";
    u32 str_len = 25;
    u8 *t = buf + 24; u32 o = 0;
    if (nargs) {
        /* mirror clang fmod_ret BTF: PTR->CONST->FWD(pt_regs), FUNC_PROTO(long, const pt_regs*), INT long, FUNC */
        *(u32*)(t+o) = 0; *(u32*)(t+o+4) = (2u<<24)|0; *(u32*)(t+o+8) = 2; o += 12;   /* 1 PTR -> 2 */
        *(u32*)(t+o) = 0; *(u32*)(t+o+4) = (10u<<24)|0; *(u32*)(t+o+8) = 3; o += 12;  /* 2 CONST -> 3 */
        *(u32*)(t+o) = 17; *(u32*)(t+o+4) = (4u<<24)|0; *(u32*)(t+o+8) = 168; o += 12; /* 3 STRUCT pt_regs size 168 */
        *(u32*)(t+o) = 0; *(u32*)(t+o+4) = (13u<<24)|1; *(u32*)(t+o+8) = 5;
        *(u32*)(t+o+12) = 6; *(u32*)(t+o+16) = 1; o += 20;                            /* 4 FUNC_PROTO ret 5 param (ctx:1) */
        *(u32*)(t+o) = 1; *(u32*)(t+o+4) = (1u<<24)|0; *(u32*)(t+o+8) = 8; *(u32*)(t+o+12) = (1u<<24)|64; o += 16; /* 5 INT long */
        *(u32*)(t+o) = 10; *(u32*)(t+o+4) = (12u<<24)|1; *(u32*)(t+o+8) = 4; o += 12; /* 6 FUNC hijack -> 4 */
    } else {
        *(u32*)(t+o) = 1; *(u32*)(t+o+4) = (1u<<24)|0; *(u32*)(t+o+8) = 8; *(u32*)(t+o+12) = (1u<<24)|64; o += 16; /* 1 INT long */
        *(u32*)(t+o) = 0; *(u32*)(t+o+4) = (13u<<24)|0; *(u32*)(t+o+8) = 1; o += 12; /* 2 FUNC_PROTO ret 1, 0 args */
        *(u32*)(t+o) = 10; *(u32*)(t+o+4) = (12u<<24)|1; *(u32*)(t+o+8) = 2; o += 12; /* 3 FUNC hijack -> 2 */
    }
    *(u16*)(buf) = 0xeb9f; buf[2] = 1; buf[3] = 0; *(u32*)(buf+4) = 24;
    *(u32*)(buf+8) = 0; *(u32*)(buf+12) = o;
    *(u32*)(buf+16) = o; *(u32*)(buf+20) = str_len;
    /* types already at buf+24 */
    memcpy(buf+24+o, strs, str_len);
    return 24 + o + str_len;
}

static char logbuf[65536];
static int btf_fdv[2] = {-1, -1};

static int load_fmod_ret(const char *target, int ret_val, const char **errmsg) {
    u32 tid = btf_find_func(target);
    *errmsg = "";
    if (!tid) { *errmsg = "func not in BTF"; return -1; }
    int nargs = (strncmp(target, "__x64_sys_", 10) == 0);
    if (btf_fdv[nargs] < 0) {
        union attr a; memset(&a, 0, sizeof a);
        u8 *bb = nargs ? prog_btf_a : prog_btf_b;
        u32 sz = make_prog_btf(bb, nargs);
        a.btf.btf = (u64)(uintptr_t)bb;
        a.btf.btf_size = sz;
        a.btf.btf_log_buf = (u64)(uintptr_t)logbuf;
        a.btf.btf_log_size = sizeof logbuf;
        a.btf.btf_log_level = 1;
        logbuf[0] = 0;
        btf_fdv[nargs] = bpf_sys(BPF_BTF_LOAD_CMD, &a, sizeof a);
        if (btf_fdv[nargs] < 0) { printf("btf load errno=%d size=%u log=%s\n", errno, sz, logbuf); *errmsg = "btf load failed"; return -2; }
    }
    int btf_prog_fd = btf_fdv[nargs];
    u32 func_type_id = nargs ? 6 : 3;
    struct bpf_insn ins[2];
    ins[0].code = 0xb7; ins[0].dst = 0; ins[0].src = 0; ins[0].off = 0; ins[0].imm = ret_val; /* mov r0, imm */
    ins[1].code = 0x95; ins[1].dst = 0; ins[1].src = 0; ins[1].off = 0; ins[1].imm = 0;     /* exit */
    struct bpf_func_info fi = { 0, func_type_id };
    union attr a; memset(&a, 0, sizeof a);
    a.prog.prog_type = BPF_PROG_TYPE_TRACING;
    a.prog.insn_cnt = 2;
    a.prog.insns = (u64)(uintptr_t)ins;
    a.prog.license = (u64)(uintptr_t)"GPL";
    a.prog.log_level = 1; a.prog.log_size = sizeof logbuf;
    a.prog.log_buf = (u64)(uintptr_t)logbuf;
    strcpy(a.prog.prog_name, "hijack");
    a.prog.expected_attach_type = BPF_MODIFY_RETURN;
    a.prog.prog_btf_fd = (u32)btf_prog_fd;
    a.prog.func_info_rec_size = sizeof(struct bpf_func_info);
    a.prog.func_info = (u64)(uintptr_t)&fi;
    a.prog.func_info_cnt = 1;
    a.prog.attach_btf_id = tid;
    a.prog.attach_btf_obj_fd = 0;
    logbuf[0] = 0;
    int fd = bpf_sys(BPF_PROG_LOAD_CMD, &a, sizeof a);
    if (fd < 0) { printf("prog load errno=%d target=%s tid=%u\n", errno, target, tid); *errmsg = logbuf; return -3; }
    union attr l; memset(&l, 0, sizeof l);
    l.link.prog_fd = (u32)fd;
    l.link.target_fd = 0;
    l.link.attach_type = BPF_MODIFY_RETURN;
    int lfd = bpf_sys(BPF_LINK_CREATE_CMD, &l, sizeof l);
    if (lfd < 0) { printf("link_create errno=%d\n", errno); *errmsg = "link_create failed"; close(fd); return -4; }
    close(fd);
    return lfd;
}

static double bench_cgt(int n) {
    struct timespec ts; u64 t0 = rdtsc();
    for (int i = 0; i < n; i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (double)(rdtsc()-t0)/n;
}
static double uptime_s(void){ FILE *f=fopen("/proc/uptime","r"); double u=0; if(f){ if(fscanf(f,"%lf",&u)!=1) u=0; fclose(f);} return u; }

int main(void) {
    printf("=== raw loader start uid=%d ===\n", getuid());
    printf("offsets: prog_type=%zu insns=%zu license=%zu log_buf=%zu prog_name=%zu prog_btf_fd=%zu func_info=%zu attach_btf_id=%zu attach_obj=%zu sizeof_prog=%zu union=%zu\n",
      offsetof(union attr, prog.prog_type), offsetof(union attr, prog.insns), offsetof(union attr, prog.license),
      offsetof(union attr, prog.log_buf), offsetof(union attr, prog.prog_name), offsetof(union attr, prog.prog_btf_fd),
      offsetof(union attr, prog.func_info), offsetof(union attr, prog.attach_btf_id), offsetof(union attr, prog.attach_btf_obj_fd),
      sizeof(((union attr*)0)->prog), sizeof(union attr));
    FILE *f = fopen("/sys/kernel/btf/vmlinux", "rb");
    if (f) { fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
        vtxt = malloc(sz); vsize = sz; if (fread(vtxt, 1, sz, f) != (size_t)sz) vtxt = NULL; fclose(f); }
    printf("vmlinux btf loaded: %s (%u bytes)\n", vtxt ? "yes" : "no", vsize);

    const char *msg;
    int lfd;
    { /* sanity: load a plain socket filter program with the same attr layout */
      struct bpf_insn ins[2];
      ins[0].code=0xb7; ins[0].dst=0; ins[0].src=0; ins[0].off=0; ins[0].imm=0;
      ins[1].code=0x95; ins[1].dst=0; ins[1].src=0; ins[1].off=0; ins[1].imm=0;
      union attr a; memset(&a,0,sizeof a);
      a.prog.prog_type=1; a.prog.insn_cnt=2; a.prog.insns=(u64)(uintptr_t)ins;
      a.prog.license=(u64)(uintptr_t)"GPL"; strcpy(a.prog.prog_name,"san");
      int fd = bpf_sys(BPF_PROG_LOAD_CMD,&a,sizeof a);
      printf("socket filter sanity load: fd=%d errno=%d\n", fd, errno);
      if (fd>=0) close(fd);
    }

    /* baseline */
    double base[4], att[4];
    for (int i=0;i<4;i++) base[i] = bench_cgt(200000);

    lfd = load_fmod_ret("__x64_sys_clock_gettime", -1234, &msg);
    if (lfd >= 0) {
        struct timespec ts = {777, 888}; errno = 0;
        long r = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
        printf("cgt fmod_ret(-1234): ret=%ld errno=%d ts=%ld.%09ld (sentinel 777.000000888)\n", r, errno, ts.tv_sec, ts.tv_nsec);
        struct timespec tv = {777,888}; clock_gettime(CLOCK_MONOTONIC, &tv);
        printf("glibc clock_gettime while fmod_ret active: %ld.%09ld\n", tv.tv_sec, tv.tv_nsec);
        close(lfd);
        struct timespec ts2; errno=0; r = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts2);
        printf("after detach: ret=%ld errno=%d ts=%ld.%09ld\n", r, errno, ts2.tv_sec, ts2.tv_nsec);
    } else {
        printf("cgt fmod_ret FAILED: %s\n", msg);
        /* experiment: load without program BTF */
        u32 tid2 = btf_find_func("__x64_sys_clock_gettime");
        struct bpf_insn ins2[2]; ins2[0].code=0xb7; ins2[0].dst=0; ins2[0].src=0; ins2[0].off=0; ins2[0].imm=-1234;
        ins2[1].code=0x95; ins2[1].dst=0; ins2[1].src=0; ins2[1].off=0; ins2[1].imm=0;
        union attr b; memset(&b,0,sizeof b); logbuf[0]=0;
        b.prog.prog_type=BPF_PROG_TYPE_TRACING; b.prog.insn_cnt=2;
        b.prog.insns=(u64)(uintptr_t)ins2; b.prog.license=(u64)(uintptr_t)"GPL";
        b.prog.log_level=1; b.prog.log_size=sizeof logbuf; b.prog.log_buf=(u64)(uintptr_t)logbuf;
        strcpy(b.prog.prog_name,"nobtf"); b.prog.expected_attach_type=BPF_MODIFY_RETURN;
        b.prog.attach_btf_id=tid2;
        int f2=bpf_sys(BPF_PROG_LOAD_CMD,&b,sizeof b);
        printf("no-prog-BTF load: fd=%d errno=%d\n", f2, errno);
        if (f2>=0) close(f2);
        /* experiment: fentry instead of fmod_ret */
        b.prog.expected_attach_type = 24;
        b.prog.prog_btf_fd = (u32)btf_fdv[1];
        struct bpf_func_info fi2 = {0, 6};
        b.prog.func_info_rec_size = sizeof fi2; b.prog.func_info = (u64)(uintptr_t)&fi2; b.prog.func_info_cnt = 1;
        int f3=bpf_sys(BPF_PROG_LOAD_CMD,&b,sizeof b);
        printf("fentry load: fd=%d errno=%d log=%s\n", f3, errno, logbuf);
        if (f3>=0) close(f3);
    }

    lfd = load_fmod_ret("__x64_sys_clock_gettime", 0, &msg);
    if (lfd >= 0) {
        for (int i=0;i<4;i++) att[i] = bench_cgt(200000);
        struct timespec ts = {777,888}; long r = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
        printf("cgt0 pass-through: ret=%ld ts=%ld.%09ld\n", r, ts.tv_sec, ts.tv_nsec);
        int n=1000000; struct timespec t2; double u0=uptime_s();
        for (int i=0;i<n;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t2);
        double dt=uptime_s()-u0;
        printf("rate with pass-through fmod_ret: %.0f calls/s (%.1f ns/call)\n", n/dt, dt*1e9/n);
        close(lfd);
        u0=uptime_s(); for (int i=0;i<n;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t2); dt=uptime_s()-u0;
        printf("rate baseline: %.0f calls/s (%.1f ns/call)\n", n/dt, dt*1e9/n);
        printf("cycles/op baseline: %.1f %.1f %.1f %.1f | pass-through: %.1f %.1f %.1f %.1f | delta %+.1f cyc (%+.2f%%)\n",
            base[0],base[1],base[2],base[3], att[0],att[1],att[2],att[3],
            ((att[0]+att[1]+att[2]+att[3])-(base[0]+base[1]+base[2]+base[3]))/4.0,
            100.0*(((att[0]+att[1]+att[2]+att[3])/(base[0]+base[1]+base[2]+base[3]))-1.0));
    } else printf("cgt0 FAILED: %s\n", msg);

    lfd = load_fmod_ret("__x64_sys_getrandom", 0, &msg);
    if (lfd >= 0) {
        u8 b[16]={0}; errno=0; long r = syscall(SYS_getrandom, b, 16, 0);
        printf("getrandom pass-through(0): ret=%ld errno=%d data=%02x%02x\n", r, errno, b[0], b[1]);
        close(lfd);
    } else printf("getrandom FAILED: %s\n", msg);

    lfd = load_fmod_ret("__x64_sys_getrandom", -99, &msg);
    if (lfd >= 0) {
        u8 b[16]={0}; errno=0; long r = syscall(SYS_getrandom, b, 16, 0);
        printf("getrandom fmod_ret(-99): ret=%ld errno=%d\n", r, errno);
        close(lfd);
    } else printf("getrandom(-99) FAILED: %s\n", msg);

    lfd = load_fmod_ret("__x64_sys_gettimeofday", -77, &msg);
    if (lfd >= 0) {
        struct timeval tv = {777,888}; errno=0; long r = syscall(SYS_gettimeofday, &tv, NULL);
        printf("gettimeofday fmod_ret(-77): ret=%ld errno=%d tv=%ld.%06ld\n", r, errno, (long)tv.tv_sec, (long)tv.tv_usec);
        close(lfd);
    } else printf("gettimeofday FAILED: %s\n", msg);

    lfd = load_fmod_ret("__x64_sys_time", -55, &msg);
    if (lfd >= 0) {
        errno=0; long r = syscall(201, NULL);
        printf("time fmod_ret(-55): ret=%ld errno=%d | glibc time()=%ld\n", r, errno, (long)time(NULL));
        close(lfd);
    } else printf("time FAILED: %s\n", msg);

    const char *deny[] = {"ktime_get", "ktime_get_real_seconds", "ktime_get_mono_fast_ns", "get_random_u64", "get_random_u32", "ktime_get_ns"};
    for (int i=0;i<6;i++) {
        lfd = load_fmod_ret(deny[i], 12345, &msg);
        if (lfd >= 0) { printf("fmod_ret(%s): ATTACHED (unexpected)\n", deny[i]); close(lfd); }
        else {
            int ml = (int)strlen(msg);
            printf("fmod_ret(%s): FAILED (len %d): %s\n", deny[i], ml, msg);
        }
    }
    printf("=== raw loader done ===\n");
    return 0;
}

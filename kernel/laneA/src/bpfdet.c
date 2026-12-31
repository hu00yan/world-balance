#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <sys/syscall.h>
#include <time.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <fcntl.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t s16; typedef int32_t s32;

struct bpf_insn { u8 code; u8 dst_reg:4; u8 src_reg:4; s16 off; s32 imm; };

#define BPF_LD   0x00
#define BPF_LDX  0x01
#define BPF_ST   0x02
#define BPF_STX  0x03
#define BPF_JMP  0x05
#define BPF_ALU64 0x07
#define BPF_W    0x00
#define BPF_DW   0x18
#define BPF_IMM  0x00
#define BPF_MEM  0x60
#define BPF_K    0x00
#define BPF_X    0x08
#define BPF_ADD  0x00
#define BPF_MUL  0x20
#define BPF_DIV  0x30
#define BPF_MOD  0x90
#define BPF_XOR  0xa0
#define BPF_MOV  0xb0
#define BPF_JA   0x00
#define BPF_JEQ  0x10
#define BPF_JNE  0x50
#define BPF_JLE  0xb0
#define BPF_CALL 0x80
#define BPF_EXIT 0x90
#define BPF_PSEUDO_MAP_FD 1

#define CMD_MAP_CREATE 0
#define CMD_PROG_LOAD 5
#define CMD_RAW_TP_OPEN 17
#define MAP_ARRAY 2
#define PROG_RAW_TRACEPOINT 17
#define FN_map_lookup_elem 1
#define FN_probe_write_user 36
#define FN_probe_read_kernel 113

struct attr_map { u32 map_type, key_size, value_size, max_entries; };
struct attr_prog { u32 prog_type, insn_cnt; u64 insns; u64 license; u32 log_level, log_size; u64 log_buf; u32 kern_version, prog_flags; };
struct attr_rawtp { u64 name; u32 prog_fd; u32 pad; };

#ifndef SYS_bpf
#define SYS_bpf 321
#endif

static int bpf_call(int cmd, void *attr, unsigned size) {
    return (int)syscall(SYS_bpf, cmd, attr, size);
}

static int map_create(u32 type, u32 ksz, u32 vsz, u32 max) {
    struct attr_map a;
    memset(&a, 0, sizeof a);
    a.map_type = type; a.key_size = ksz; a.value_size = vsz; a.max_entries = max;
    int fd = bpf_call(CMD_MAP_CREATE, &a, sizeof a);
    if (fd < 0) fprintf(stderr, "BPF_MAP_CREATE failed: %s\n", strerror(errno));
    return fd;
}

#define I(code_, dst_, src_, off_, imm_) \
    ((struct bpf_insn){.code = (code_), .dst_reg = (dst_), .src_reg = (src_), .off = (off_), .imm = (imm_)})

struct prog { struct bpf_insn ins[512]; int n; };
static int E(struct prog *p, struct bpf_insn i) { p->ins[p->n] = i; return p->n++; }
static void ld_map(struct prog *p, int dst, int fd) {
    E(p, I(BPF_LD|BPF_DW|BPF_IMM, dst, BPF_PSEUDO_MAP_FD, 0, fd));
    E(p, I(0, 0, 0, 0, 0));
}
static void ldx_dw(struct prog *p, int dst, int src, int off) { E(p, I(BPF_LDX|BPF_DW|BPF_MEM, dst, src, off, 0)); }
static void stx_dw(struct prog *p, int dst, int src, int off) { E(p, I(BPF_STX|BPF_DW|BPF_MEM, dst, src, off, 0)); }
static void mov_reg(struct prog *p, int d, int s) { E(p, I(BPF_ALU64|BPF_MOV|BPF_X, d, s, 0, 0)); }
static void mov_imm(struct prog *p, int d, int imm) { E(p, I(BPF_ALU64|BPF_MOV|BPF_K, d, 0, 0, imm)); }
static void alu(struct prog *p, int op, int d, int imm) { E(p, I(BPF_ALU64|op|BPF_K, d, 0, 0, imm)); }
static int load_prog(struct prog *p, const char *tag) {
    static char log[65536];
    memset(log, 0, sizeof log);
    struct attr_prog a;
    memset(&a, 0, sizeof a);
    a.prog_type = PROG_RAW_TRACEPOINT;
    a.insn_cnt = (u32)p->n;
    a.insns = (u64)(uintptr_t)p->ins;
    a.license = (u64)(uintptr_t)"GPL";
    a.log_level = 1;
    a.log_size = sizeof log;
    a.log_buf = (u64)(uintptr_t)log;
    int fd = bpf_call(CMD_PROG_LOAD, &a, sizeof a);
    if (fd < 0) fprintf(stderr, "%s BPF_PROG_LOAD failed: %s\n%s\n", tag, strerror(errno), log);
    return fd;
}

struct attr_lookup { u32 map_fd; u32 pad; u64 key; u64 value; u64 flags; };
static int map_lookup(int fd, u32 key, void *val) {
    struct attr_lookup a;
    memset(&a, 0, sizeof a);
    a.map_fd = (u32)fd;
    a.key = (u64)(uintptr_t)&key;
    a.value = (u64)(uintptr_t)val;
    return bpf_call(1, &a, sizeof a);
}

static int raw_tp_open(const char *name, int prog_fd) {
    struct attr_rawtp a;
    memset(&a, 0, sizeof a);
    a.name = (u64)(uintptr_t)name;
    a.prog_fd = (u32)prog_fd;
    return bpf_call(CMD_RAW_TP_OPEN, &a, sizeof a);
}

/* sys_enter: remember the user pointers of clock_gettime / getrandom */
static int build_enter(int mc, int mr) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);                                   // r6 = ctx
    ldx_dw(&p, 7, 6, 0);                                 // r7 = args[0] = pt_regs*
    ldx_dw(&p, 2, 6, 8);                                 // r2 = args[1] = id
    int j_clock = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, 228));
    int j_rand  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, 318));
    int j_exit  = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_clock = p.n;
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);        // &stack[-16]
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 104);         // &regs->si
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int j_c0 = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mc);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_c1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 3, 10, -16);
    stx_dw(&p, 0, 3, 0);
    int j_cdone = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_rand = p.n;
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 112);         // &regs->di (buf)
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int j_r0 = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -24);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 104);         // &regs->si (len)
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int j_r1 = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_r2 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 3, 10, -16);
    ldx_dw(&p, 4, 10, -24);
    stx_dw(&p, 0, 3, 0);
    stx_dw(&p, 0, 4, 8);
    int j_rdone = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_exit = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));

    p.ins[j_clock].off = (s16)(l_clock - j_clock - 1);
    p.ins[j_rand].off  = (s16)(l_rand  - j_rand  - 1);
    p.ins[j_exit].off  = (s16)(l_exit  - j_exit  - 1);
    p.ins[j_c0].off    = (s16)(l_exit  - j_c0    - 1);
    p.ins[j_c1].off    = (s16)(l_exit  - j_c1    - 1);
    p.ins[j_cdone].off = (s16)(l_exit  - j_cdone - 1);
    p.ins[j_r0].off    = (s16)(l_exit  - j_r0    - 1);
    p.ins[j_r1].off    = (s16)(l_exit  - j_r1    - 1);
    p.ins[j_r2].off    = (s16)(l_exit  - j_r2    - 1);
    p.ins[j_rdone].off = (s16)(l_exit  - j_rdone - 1);

    return load_prog(&p, "enter");
}

/* sys_exit: rewrite what userspace sees from clock_gettime and getrandom */
static int build_exit(int mc, int mr, int mctr, int mhits) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);                                   // ctx
    ldx_dw(&p, 7, 6, 0);                                 // r7 = args[0] = pt_regs*
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -40);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 120);         // &regs->orig_ax
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    ldx_dw(&p, 7, 10, -40);                              // r7 = syscall nr
    /* hits++ diagnostic + remember last seen id */
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mhits);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_h0 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 3, 0, 0);
    alu(&p, BPF_ADD, 3, 1);
    stx_dw(&p, 0, 3, 0);
    stx_dw(&p, 0, 7, 8);
    int l_after_hits = p.n;
    int j_clock = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 228));
    int j_rand  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 318));
    int j_exit1 = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_clock = p.n;
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mc);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_c1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 0, 0);                                 // r7 = tp ptr

    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mctr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_c2 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 8, 0, 0);                                 // counter
    mov_reg(&p, 9, 8);
    alu(&p, BPF_ADD, 9, 1);
    stx_dw(&p, 0, 9, 0);

    mov_reg(&p, 2, 8);
    alu(&p, BPF_DIV, 2, 1000);
    alu(&p, BPF_ADD, 2, 1700000000);
    mov_reg(&p, 3, 8);
    alu(&p, BPF_MOD, 3, 1000);
    alu(&p, BPF_MUL, 3, 1000000);
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -24, 0));
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -16, 0));

    mov_reg(&p, 1, 7);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -24);
    mov_imm(&p, 3, 16);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));
    int j_cdone = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_rand = p.n;
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_r1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 0, 0);
    ldx_dw(&p, 8, 0, 8);
    int j_skip = E(&p, I(BPF_JMP|BPF_JLE|BPF_K, 8, 0, 0, 16));
    mov_imm(&p, 8, 16);
    int l_after = p.n;
    int j_zero = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, 0));

    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mctr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_r2 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 9, 0, 0);
    mov_reg(&p, 2, 9);
    alu(&p, BPF_ADD, 2, 1);
    stx_dw(&p, 0, 2, 0);

    mov_reg(&p, 2, 9);
    alu(&p, BPF_XOR, 2, 0x5deece66);
    alu(&p, BPF_ADD, 2, 0x61c88647);
    mov_reg(&p, 3, 9);
    alu(&p, BPF_ADD, 3, 0x1e3779b9);
    alu(&p, BPF_XOR, 3, 0x2deadbee);
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -32, 0));
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -24, 0));

    mov_reg(&p, 1, 7);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -32);
    mov_reg(&p, 3, 8);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));

    int l_exit = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));

    p.ins[j_h0].off    = (s16)(l_after_hits - j_h0 - 1);
    p.ins[j_clock].off = (s16)(l_clock - j_clock - 1);
    p.ins[j_rand].off  = (s16)(l_rand  - j_rand  - 1);
    p.ins[j_exit1].off = (s16)(l_exit  - j_exit1 - 1);
    p.ins[j_c1].off    = (s16)(l_exit  - j_c1    - 1);
    p.ins[j_c2].off    = (s16)(l_exit  - j_c2    - 1);
    p.ins[j_cdone].off = (s16)(l_exit  - j_cdone - 1);
    p.ins[j_r1].off    = (s16)(l_exit  - j_r1    - 1);
    p.ins[j_r2].off    = (s16)(l_exit  - j_r2    - 1);
    p.ins[j_skip].off  = (s16)(l_after - j_skip  - 1);
    p.ins[j_zero].off  = (s16)(l_exit  - j_zero  - 1);

    return load_prog(&p, "exit");
}

static unsigned long long rdtsc(void) {
    unsigned lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}

static void run_date(const char *tag) {
    int p[2];
    if (pipe(p) != 0) return;
    pid_t pid = fork();
    if (pid == 0) {
        dup2(p[1], 1); close(p[0]); close(p[1]);
        execl("/bin/busybox", "busybox", "date", "+%s", (char *)0);
        _exit(127);
    }
    close(p[1]);
    char buf[128];
    ssize_t n = read(p[0], buf, sizeof buf - 1);
    if (n < 0) n = 0;
    buf[n] = 0;
    close(p[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    printf("  %s busybox date: %s", tag, buf);
}

static void show_clocksource(const char *tag) {
    int fd = open("/sys/devices/system/clocksource/clocksource0/current_clocksource", 0);
    char buf[64]; memset(buf, 0, sizeof buf);
    if (fd >= 0) { ssize_t r = read(fd, buf, sizeof buf - 1); (void)r; close(fd); }
    for (char *q = buf; *q; q++) if (*q == '\n') *q = 0;
    printf("  %s clocksource: %s\n", tag, buf);
}

static void set_clocksource(const char *name) {
    int fd = open("/sys/devices/system/clocksource/clocksource0/current_clocksource", O_WRONLY);
    if (fd < 0) { printf("  set clocksource %s: open failed\n", name); return; }
    ssize_t w = write(fd, name, strlen(name));
    close(fd);
    printf("  set clocksource -> %s (%zd)\n", name, w);
}

static void sample_clock(void) {
    struct timespec ts, t2;
    for (int i = 0; i < 3; i++) {
        clock_gettime(CLOCK_REALTIME, &ts);
        syscall(SYS_clock_gettime, CLOCK_REALTIME, &t2);
        printf("  vDSO %lld.%09ld | SYS %lld.%09ld\n",
               (long long)ts.tv_sec, ts.tv_nsec, (long long)t2.tv_sec, t2.tv_nsec);
    }
}

static void sample_rand(void) {
    unsigned char b[16];
    for (int i = 0; i < 2; i++) {
        long r = getrandom(b, sizeof b, 0);
        printf("  getrandom(%ld): ", r);
        for (unsigned j = 0; j < sizeof b; j++) printf("%02x", b[j]);
        printf("\n");
    }
}

static unsigned long long ctr_now(int mctr) {
    u64 v = 0;
    map_lookup(mctr, 0, &v);
    return (unsigned long long)v;
}

static void bench_rand(void) {
    unsigned char b[16];
    int N = 100000;
    unsigned long long s = rdtsc();
    for (int i = 0; i < N; i++) getrandom(b, sizeof b, 0);
    unsigned long long e = rdtsc();
    printf("  bench getrandom:             %.1f cyc/op\n", (double)(e - s) / N);
}

static void bench(void) {
    struct timespec ts;
    int N = 200000;
    unsigned long long s = rdtsc();
    for (int i = 0; i < N; i++) syscall(SYS_clock_gettime, CLOCK_REALTIME, &ts);
    unsigned long long e = rdtsc();
    printf("  bench syscall clock_gettime: %.1f cyc/op\n", (double)(e - s) / N);
    s = rdtsc();
    for (int i = 0; i < N; i++) clock_gettime(CLOCK_REALTIME, &ts);
    e = rdtsc();
    printf("  bench clock_gettime():       %.1f cyc/op\n", (double)(e - s) / N);
}

int main(void) {
    printf("=== baseline (no ebpf) ===\n");
    show_clocksource("baseline");
    run_date("baseline");
    sample_clock();
    sample_rand();
    bench();
    bench_rand();

    int mc   = map_create(MAP_ARRAY, 4, 16, 1);
    int mr   = map_create(MAP_ARRAY, 4, 16, 1);
    int mctr = map_create(MAP_ARRAY, 4, 8, 1);
    int mhits = map_create(MAP_ARRAY, 4, 16, 1);
    if (mc < 0 || mr < 0 || mctr < 0) return 1;
    int pe = build_enter(mc, mr);
    int px = build_exit(mc, mr, mctr, mhits);
    if (pe < 0 || px < 0) return 1;
    int le = raw_tp_open("sys_enter", pe);
    int lx = raw_tp_open("sys_exit", px);
    if (le < 0 || lx < 0) { fprintf(stderr, "raw_tp_open: %s\n", strerror(errno)); return 1; }

    printf("=== ebpf attached ===\n");
    show_clocksource("after   ");
    unsigned long long c0 = ctr_now(mctr);
    run_date("after   ");
    unsigned long long c1 = ctr_now(mctr);
    printf("  counter delta across busybox date (0 => vDSO bypassed the syscall layer): %llu\n", c1 - c0);
    set_clocksource("acpi_pm");   run_date("acpi_pm ");
    set_clocksource("hpet");      run_date("hpet    ");
    set_clocksource("tsc");       run_date("tsc     ");
    set_clocksource("kvm-clock"); run_date("kvmclk  ");
    sample_clock();
    bench_rand();
    sample_rand();
    bench();
    sample_clock();
    sample_rand();
    u64 v = 0; u64 vv[2] = {0, 0};
    map_lookup(mhits, 0, vv); printf("  diag: sys_exit hits=%llu lastword=0x%llx\n", (unsigned long long)vv[0], (unsigned long long)vv[1]);
    map_lookup(mctr, 0, &v); printf("  diag: counter=%llu\n", (unsigned long long)v);
    map_lookup(mc, 0, &v); printf("  diag: clock_saved_ptr=0x%llx\n", (unsigned long long)v);
    map_lookup(mr, 0, &v); printf("  diag: rand_saved_ptr=0x%llx\n", (unsigned long long)v);
    printf("=== end ===\n");
    return 0;
}

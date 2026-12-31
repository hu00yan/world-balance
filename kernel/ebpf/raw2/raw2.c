#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/syscall.h>
#include <sys/random.h>
#include <sys/time.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int16_t s16; typedef int32_t s32;

struct bpf_insn { u8 code; u8 dst:4; u8 src:4; s16 off; s32 imm; };

#define NR_BPF 321
#define BPF_PROG_LOAD_CMD 5
#define BPF_RAW_TP_OPEN 17

union attr {
    struct { u32 prog_type, insn_cnt; u64 insns, license; u32 log_level, log_size; u64 log_buf; } prog;
    struct { u64 name; u32 prog_fd; } rawtp;
    char pad[128];
};
static int bpf_sys(int cmd, union attr *a, unsigned sz) { return (int)syscall(NR_BPF, cmd, a, sz); }

#define I(code, dst, src, off, imm) ((struct bpf_insn){ code, dst, src, off, imm })
#define LDX_DW(DST, SRC, OFF) I(0x79, DST, SRC, OFF, 0)
#define ST_DW(DST, OFF, IMM) I(0x7a, DST, 0, OFF, IMM)
#define MOV_REG(DST, SRC) I(0xbf, DST, SRC, 0, 0)
#define MOV_IMM(DST, IMM) I(0xb7, DST, 0, 0, IMM)
#define ADD_IMM(DST, IMM) I(0x07, DST, 0, 0, IMM)
#define JNE_IMM(DST, IMM, OFF) I(0x55, DST, 0, OFF, IMM)
#define JA(OFF) I(0x05, 0, 0, OFF, 0)
#define CALL(FN) I(0x85, 0, 0, 0, FN)
#define EXIT_INSN() I(0x95, 0, 0, 0, 0)

static inline u64 rdtsc(void){ u32 a,d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return ((u64)d<<32)|a; }
static double uptime_s(void){ FILE *f=fopen("/proc/uptime","r"); double u=0; if(f){ if(fscanf(f,"%lf",&u)!=1) u=0; fclose(f);} return u; }

int main(void) {
    printf("=== raw2 start ===\n");
    struct bpf_insn p[64]; int n = 0;
    p[n++] = LDX_DW(6, 1, 0);                    /* r6 = ctx->args[0] = regs* */
    p[n++] = MOV_REG(1, 10); p[n++] = ADD_IMM(1, -8);
    p[n++] = MOV_IMM(2, 8);
    p[n++] = MOV_REG(3, 6); p[n++] = ADD_IMM(3, 120);
    p[n++] = CALL(113);                          /* read orig_ax -> fp-8 */
    p[n++] = LDX_DW(7, 10, -8);
    p[n] = JNE_IMM(7, 228, 0); int j1 = n++;
    /* clock_gettime branch */
    p[n++] = MOV_REG(1, 10); p[n++] = ADD_IMM(1, -16);
    p[n++] = MOV_IMM(2, 8);
    p[n++] = MOV_REG(3, 6); p[n++] = ADD_IMM(3, 104);
    p[n++] = CALL(113);                          /* read arg1 (ts ptr, rsi) -> fp-16 */
    p[n++] = LDX_DW(1, 10, -16);
    p[n++] = MOV_REG(2, 10); p[n++] = ADD_IMM(2, -32);
    p[n++] = ST_DW(10, -32, 0x6553f100);
    p[n++] = ST_DW(10, -24, 0x26fff368);
    p[n++] = MOV_IMM(3, 16);
    p[n++] = CALL(36);
    p[n++] = EXIT_INSN();
    p[j1].off = n - j1 - 1;
    p[n] = JNE_IMM(7, 318, 0); int j2 = n++;
    /* getrandom branch */
    p[n++] = MOV_REG(1, 10); p[n++] = ADD_IMM(1, -16);
    p[n++] = MOV_IMM(2, 8);
    p[n++] = MOV_REG(3, 6); p[n++] = ADD_IMM(3, 112);
    p[n++] = CALL(113);
    p[n++] = LDX_DW(1, 10, -16);
    p[n++] = MOV_REG(2, 10); p[n++] = ADD_IMM(2, -48);
    p[n++] = ST_DW(10, -48, 0x12345678);
    p[n++] = ST_DW(10, -40, 0x7f5a3c91);
    p[n++] = MOV_IMM(3, 16);
    p[n++] = CALL(36);
    p[n++] = EXIT_INSN();
    p[j2].off = n - j2 - 1;
    p[n++] = MOV_IMM(0, 0);
    p[n++] = EXIT_INSN();

    /* baseline */
    struct timespec ts; u64 t0, t1; int N = 200000;
    syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    printf("baseline clock_gettime: %ld.%09ld\n", ts.tv_sec, ts.tv_nsec);
    unsigned char rb[16]; syscall(SYS_getrandom, rb, 16, 0);
    printf("baseline getrandom: %02x%02x%02x%02x\n", rb[0], rb[1], rb[2], rb[3]);
    t0 = rdtsc(); for (int i=0;i<N;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts); t1 = rdtsc();
    double c0 = (double)(t1-t0)/N;
    t0 = rdtsc(); for (int i=0;i<N;i++) syscall(SYS_getrandom, rb, 16, 0); t1 = rdtsc();
    double r0 = (double)(t1-t0)/N;
    double u0 = uptime_s();
    for (int i=0;i<N;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    double dtu = uptime_s()-u0;
    printf("baseline: cgt %.1f cyc/op, getrandom %.1f cyc/op, cgt rate %.0f/s\n", c0, r0, N/dtu);

    /* load program */
    char log[8192]; log[0]=0;
    union attr a; memset(&a, 0, sizeof a);
    a.prog.prog_type = 17; /* RAW_TRACEPOINT */
    a.prog.insn_cnt = n;
    a.prog.insns = (u64)(uintptr_t)p;
    a.prog.license = (u64)(uintptr_t)"GPL";
    a.prog.log_level = 1; a.prog.log_size = sizeof log; a.prog.log_buf = (u64)(uintptr_t)log;
    int fd = bpf_sys(BPF_PROG_LOAD_CMD, &a, sizeof a);
    if (fd < 0) { printf("prog load failed errno=%d\n%s\n", errno, log); return 1; }
    printf("raw_tp prog loaded fd=%d\n", fd);
    char name[] = "sys_exit";
    union attr ra; memset(&ra, 0, sizeof ra);
    ra.rawtp.name = (u64)(uintptr_t)name; ra.rawtp.prog_fd = (u32)fd;
    int lfd = bpf_sys(BPF_RAW_TP_OPEN, &ra, sizeof ra);
    if (lfd < 0) { printf("raw_tp open failed errno=%d\n", errno); return 1; }
    printf("attached sys_exit raw tp\n");

    ts.tv_sec = 0; ts.tv_nsec = 0; syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    printf("attached clock_gettime: %ld.%09ld\n", ts.tv_sec, ts.tv_nsec);
    memset(rb, 0, 16); syscall(SYS_getrandom, rb, 16, 0);
    printf("attached getrandom: %02x%02x%02x%02x%02x%02x%02x%02x\n", rb[0],rb[1],rb[2],rb[3],rb[4],rb[5],rb[6],rb[7]);
    int same = 1, same_r = 1;
    for (int i=0;i<5;i++) { struct timespec t2; syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &t2); if (t2.tv_sec!=ts.tv_sec||t2.tv_nsec!=ts.tv_nsec) same=0; }
    for (int i=0;i<5;i++) { unsigned char b2[16]; syscall(SYS_getrandom, b2, 16, 0); if (memcmp(b2,rb,16)) same_r=0; }
    printf("determinism check: clock repeated identical=%d, random repeated identical=%d\n", same, same_r);
    t0 = rdtsc(); for (int i=0;i<N;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts); t1 = rdtsc();
    double c1 = (double)(t1-t0)/N;
    t0 = rdtsc(); for (int i=0;i<N;i++) syscall(SYS_getrandom, rb, 16, 0); t1 = rdtsc();
    double r1 = (double)(t1-t0)/N;
    u0 = uptime_s(); for (int i=0;i<N;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts); dtu = uptime_s()-u0;
    printf("attached: cgt %.1f cyc/op (%+.1f%%), getrandom %.1f cyc/op (%+.1f%%), cgt rate %.0f/s\n",
        c1, 100.0*(c1/c0-1.0), r1, 100.0*(r1/r0-1.0), N/dtu);
    printf("=== raw2 done ===\n");
    return 0;
}

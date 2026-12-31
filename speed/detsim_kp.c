
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t s16; typedef int32_t s32;

struct bpf_insn { u8 code; u8 dst_reg:4; u8 src_reg:4; s16 off; s32 imm; };
#define BPF_LD 0x00
#define BPF_LDX 0x01
#define BPF_ST 0x02
#define BPF_STX 0x03
#define BPF_JMP 0x05
#define BPF_ALU64 0x07
#define BPF_W 0x00
#define BPF_DW 0x18
#define BPF_IMM 0x00
#define BPF_MEM 0x60
#define BPF_K 0x00
#define BPF_X 0x08
#define BPF_ADD 0x00
#define BPF_MUL 0x20
#define BPF_DIV 0x30
#define BPF_MOD 0x90
#define BPF_MOV 0xb0
#define BPF_JA 0x00
#define BPF_JEQ 0x10
#define BPF_JNE 0x50
#define BPF_CALL 0x80
#define BPF_EXIT 0x90
#define BPF_PSEUDO_MAP_FD 1

#define CMD_MAP_CREATE 0
#define CMD_PROG_LOAD 5
#define MAP_ARRAY 2
#define PROG_KPROBE 2
#define FN_map_lookup_elem 1
#define FN_probe_write_user 36
#define FN_probe_read_kernel 113

#ifndef SYS_bpf
#define SYS_bpf 321
#endif
#ifndef SYS_perf_event_open
#define SYS_perf_event_open 298
#endif

struct attr_map { u32 map_type, key_size, value_size, max_entries; };
struct attr_prog_load2 {
    u32 prog_type, insn_cnt; u64 insns, license;
    u32 log_level, log_size; u64 log_buf;
    u32 kern_version, prog_flags; char prog_name[16];
    u32 prog_ifindex, expected_attach_type, prog_btf_fd, func_info_rec_size;
    u64 func_info; u32 func_info_cnt, line_info_rec_size;
    u64 line_info; u32 line_info_cnt, attach_btf_id, attach_btf_obj_fd;
};
static int bpf_call(int cmd, void *attr, unsigned size) { return (int)syscall(SYS_bpf, cmd, attr, size); }
static int map_create(u32 type, u32 ksz, u32 vsz, u32 max) {
    struct attr_map a; memset(&a, 0, sizeof a);
    a.map_type = type; a.key_size = ksz; a.value_size = vsz; a.max_entries = max;
    int fd = bpf_call(CMD_MAP_CREATE, &a, sizeof a);
    if (fd < 0) fprintf(stderr, "MAP_CREATE: %s\n", strerror(errno));
    return fd;
}
#define I(code_, dst_, src_, off_, imm_) ((struct bpf_insn){.code=(code_),.dst_reg=(dst_),.src_reg=(src_),.off=(off_),.imm=(imm_)})
struct prog { struct bpf_insn ins[512]; int n; };
static int E(struct prog *p, struct bpf_insn i) { p->ins[p->n] = i; return p->n++; }
static void ld_map(struct prog *p, int dst, int fd) {
    E(p, I(BPF_LD|BPF_DW|BPF_IMM, dst, BPF_PSEUDO_MAP_FD, 0, fd));
    E(p, I(0,0,0,0,0));
}
static void ldx_dw(struct prog *p, int d, int s, int o) { E(p, I(BPF_LDX|BPF_DW|BPF_MEM, d, s, o, 0)); }
static void stx_dw(struct prog *p, int d, int s, int o) { E(p, I(BPF_STX|BPF_DW|BPF_MEM, d, s, o, 0)); }
static void mov_reg(struct prog *p, int d, int s) { E(p, I(BPF_ALU64|BPF_MOV|BPF_X, d, s, 0, 0)); }
static void mov_imm(struct prog *p, int d, int imm) { E(p, I(BPF_ALU64|BPF_MOV|BPF_K, d, 0, 0, imm)); }
static void alu(struct prog *p, int op, int d, int imm) { E(p, I(BPF_ALU64|op|BPF_K, d, 0, 0, imm)); }

static int load_kp(struct prog *p, const char *tag) {
    static char log[65536]; memset(log, 0, sizeof log);
    struct attr_prog_load2 a; memset(&a, 0, sizeof a);
    a.prog_type = PROG_KPROBE; a.insn_cnt = (u32)p->n;
    a.insns = (u64)(uintptr_t)p->ins; a.license = (u64)(uintptr_t)"GPL";
    a.log_level = 1; a.log_size = sizeof log; a.log_buf = (u64)(uintptr_t)log;
    int fd = bpf_call(CMD_PROG_LOAD, &a, sizeof a);
    if (fd < 0) fprintf(stderr, "%s KPROBE load failed: %s\n%s\n", tag, strerror(errno), log);
    return fd;
}

/* entry: kprobe hits __x64_sys_clock_gettime(const pt_regs *regs);
 * ctx->di (offset 112) holds that regs pointer; timespec = regs->si (offset 104). */
static int build_entry(int mc) {
    struct prog p; memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 6); alu(&p, BPF_ADD, 3, 112);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int jx = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 6, 10, -16);
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -24);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 6); alu(&p, BPF_ADD, 3, 104);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int j0 = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mc);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 3, 10, -24);
    stx_dw(&p, 0, 3, 0);
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j0].off = (s16)(p.n - j0 - 1);
    p.ins[j1].off = (s16)(p.n - j1 - 1);
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    return load_kp(&p, "entry");
}

/* return: rewrite *ts = virtual time */
static int build_ret(int mc, int mctr) {
    struct prog p; memset(&p, 0, sizeof p);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mc);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j0 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 0, 0);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mctr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 8, 0, 0);
    mov_reg(&p, 9, 8); alu(&p, BPF_ADD, 9, 1);
    stx_dw(&p, 0, 9, 0);
    /* sec = 1700000000 + ctr/1000 ; nsec = (ctr%1000)*1e6 */
    mov_reg(&p, 2, 8); alu(&p, BPF_DIV, 2, 1000); alu(&p, BPF_ADD, 2, 1700000000);
    mov_reg(&p, 3, 8); alu(&p, BPF_MOD, 3, 1000); alu(&p, BPF_MUL, 3, 1000000);
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -24, 0));
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -16, 0));
    mov_reg(&p, 1, 7);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -24);
    mov_imm(&p, 3, 16);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j0].off = (s16)(p.n - j0 - 1);
    p.ins[j1].off = (s16)(p.n - j1 - 1);
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    return load_kp(&p, "ret");
}

struct perf_event_attr_min { u32 type; u32 size; u64 config; u64 sample_period; u64 sample_type;
    u64 read_format; u64 flags; u32 wakeup_events; u32 bp_type; u64 bp_addr; u64 bp_len; u64 pad[8]; };

static int kprobe_attach(const char *evname, const char *sym, int is_ret, int prog_fd) {
    char path[256], buf[64];
    int fd = open("/sys/kernel/debug/tracing/kprobe_events", O_WRONLY | O_APPEND);
    if (fd < 0) { fprintf(stderr, "open kprobe_events: %s\n", strerror(errno)); return -1; }
    snprintf(buf, sizeof buf, "%s%s:%s %s\n", is_ret ? "r" : "p", is_ret ? "dsr" : "dse", evname, sym);
    if (write(fd, buf, strlen(buf)) < 0) fprintf(stderr, "write kprobe_events: %s\n", strerror(errno));
    close(fd);
    snprintf(path, sizeof path, "/sys/kernel/debug/tracing/events/kprobes/%s/id", evname);
    int id = -1;
    fd = open(path, O_RDONLY);
    if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return -1; }
    int n = (int)read(fd, buf, sizeof buf - 1); close(fd);
    if (n <= 0) return -1; buf[n] = 0; id = atoi(buf);
    struct perf_event_attr_min a; memset(&a, 0, sizeof a);
    a.type = 2; a.size = sizeof a; a.config = (u64)id;
    a.sample_period = 1; a.wakeup_events = 1;
    int pfd = (int)syscall(SYS_perf_event_open, &a, -1, 0, -1, 0);
    if (pfd < 0) { fprintf(stderr, "perf_event_open(%s): %s\n", evname, strerror(errno)); return -1; }
    if (syscall(SYS_ioctl, pfd, 0x40042408UL, prog_fd) < 0) fprintf(stderr, "SET_BPF: %s\n", strerror(errno));
    if (syscall(SYS_ioctl, pfd, 0x2400UL, 0) < 0) fprintf(stderr, "ENABLE: %s\n", strerror(errno));
    return pfd;
}

int main(int argc, char **argv) {
    int ci = 1; u64 seed = 1;
    if (ci < argc) seed = strtoull(argv[ci++], NULL, 0);
    if (ci < argc && strcmp(argv[ci], "--") == 0) ci++;
    int mc = map_create(MAP_ARRAY, 4, 8, 1);
    int mctr = map_create(MAP_ARRAY, 4, 8, 1);
    if (mc < 0 || mctr < 0) return 1;
    int pe = build_entry(mc), pr = build_ret(mc, mctr);
    if (pe < 0 || pr < 0) return 1;
    if (kprobe_attach("dsentry", "__x64_sys_clock_gettime", 0, pe) < 0) return 1;
    if (kprobe_attach("dsret", "__x64_sys_clock_gettime", 1, pr) < 0) return 1;
    printf("KP_ATTACH ok seed=%llu\n", (unsigned long long)seed); fflush(stdout);
    if (ci < argc) { execvp(argv[ci], &argv[ci]); perror("execvp"); return 1; }
    return 0;
}

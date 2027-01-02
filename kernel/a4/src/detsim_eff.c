/* detsim A4: unified eBPF effect layer for the integrated deterministic guest.
 *
 * Usage: detsim_eff <seed> <mask> -- <cmd> [args...]
 *   mask bit 1  : raw tracepoint rewrite of clock_gettime(228) + gettimeofday(96)  [virtual clock]
 *   mask bit 2  : raw tracepoint rewrite of getrandom(318)      [virtual random]
 *   mask bit 4  : fmod_ret on __x64_sys_time (syscall boundary) [time() hook]
 *                 (replaces the expensive fmod_ret on ktime_get_real_seconds)
 *   mask bit 8  : fmod_ret skip clock_nanosleep / nanosleep     [timer / hrtimer effect]
 *   mask bit 32 : clock fast path -- exit-only raw tp, arg pointer from pt_regs (no sys_enter)
 *   mask bit 64 : clock fexit hooks (BTF fexit on __x64_sys_clock_gettime/gettimeofday; no raw tp at all)
 *
 * FTLC-compiled, hand-written BPF bytecode, raw bpf() syscalls (no libbpf/clang).
 */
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
#include <sys/ioctl.h>
#include "../../../shared/eff_core.h"
#include "../../../shared/kfault_bpf_core.h"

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
#define BPF_SUB 0x10
#define BPF_MUL 0x20
#define BPF_DIV 0x30
#define BPF_MOD 0x90
#define BPF_AND 0x50
#define BPF_JGE 0x30
#define BPF_JGT 0x20
#define BPF_B 0x10
#define BPF_H 0x08
#define BPF_XOR 0xa0
#define BPF_MOV 0xb0
#define BPF_JA 0x00
#define BPF_JEQ 0x10
#define BPF_JNE 0x50
#define BPF_JLE 0xb0
#define BPF_CALL 0x80
#define BPF_EXIT 0x90
#define BPF_PSEUDO_MAP_FD 1

#define CMD_MAP_CREATE 0
#define CMD_MAP_LOOKUP_ELEM 1
#define CMD_MAP_UPDATE_ELEM 2
#define CMD_PROG_LOAD 5
#define CMD_LINK_CREATE 28
#define MAP_ARRAY 2
#define PROG_RAW_TRACEPOINT 17
#define PROG_TYPE_TRACING 26
#define PROG_TYPE_KPROBE 2
#define ATYPE_MODIFY_RETURN 26
#define ATYPE_FEXIT 25
#define CMD_RAW_TP_OPEN 17
#define FN_map_lookup_elem 1
#define FN_map_update_elem 2
#define FN_get_current_pid_tgid 14
#define FN_get_current_comm 16
#define FN_probe_write_user 36
#define FN_override_return 58
#define FN_probe_read_user 112
#define FN_probe_read_kernel 113

#define PERF_EVENT_IOC_ENABLE 0x2400
#define PERF_EVENT_IOC_SET_BPF 0x40042408
struct perf_event_attr_local {
    u32 type; u32 size; u64 config;
    u64 sample_period; u64 sample_type; u64 read_format;
    u64 flags; u32 wakeup_events; u32 bp_type;
    u64 config1; u64 config2;
    u64 branch_sample_type; u64 sample_regs_user;
    u32 sample_stack_user; s32 clockid; u64 sample_regs_intr;
    u32 aux_watermark; u16 sample_max_stack; u16 __reserved_2;
    u32 aux_sample_size; u32 __reserved_3; u64 sig_data;
};

#ifndef SYS_bpf
#define SYS_bpf 321
#endif

struct attr_map { u32 map_type, key_size, value_size, max_entries; };
struct attr_elem { u32 map_fd; u32 pad; u64 key; u64 value; u64 flags; };
struct attr_rawtp { u64 name; u32 prog_fd; u32 pad; };

struct attr_prog_load2 {
    u32 prog_type;
    u32 insn_cnt;
    u64 insns;
    u64 license;
    u32 log_level;
    u32 log_size;
    u64 log_buf;
    u32 kern_version;
    u32 prog_flags;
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
};
struct attr_link_create { u32 prog_fd; u32 target_fd; u32 attach_type; u32 flags; };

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

static int map_update(int fd, u64 key, u64 val) {
    struct attr_elem a;
    memset(&a, 0, sizeof a);
    a.map_fd = (u32)fd; a.key = (u64)(uintptr_t)&key; a.value = (u64)(uintptr_t)&val;
    a.flags = 0;
    return bpf_call(CMD_MAP_UPDATE_ELEM, &a, sizeof a);
}

#define I(code_, dst_, src_, off_, imm_) \
    ((struct bpf_insn){.code = (code_), .dst_reg = (dst_), .src_reg = (src_), .off = (off_), .imm = (imm_)})

struct prog { struct bpf_insn ins[1024]; int n; };
static int E(struct prog *p, struct bpf_insn i) { p->ins[p->n] = i; return p->n++; }
static void ld_map(struct prog *p, int dst, int fd) {
    E(p, I(BPF_LD|BPF_DW|BPF_IMM, dst, BPF_PSEUDO_MAP_FD, 0, fd));
    E(p, I(0, 0, 0, 0, 0));
}
static void lddw(struct prog *p, int dst, u64 val) {
    E(p, I(BPF_LD|BPF_DW|BPF_IMM, dst, 0, 0, (s32)(u32)(val & 0xffffffffu)));
    E(p, I(0, 0, 0, 0, (s32)(u32)(val >> 32)));
}
static void ldx_dw(struct prog *p, int dst, int src, int off) { E(p, I(BPF_LDX|BPF_DW|BPF_MEM, dst, src, off, 0)); }
static void stx_dw(struct prog *p, int dst, int src, int off) { E(p, I(BPF_STX|BPF_DW|BPF_MEM, dst, src, off, 0)); }
static void mov_reg(struct prog *p, int d, int s) { E(p, I(BPF_ALU64|BPF_MOV|BPF_X, d, s, 0, 0)); }
static void mov_imm(struct prog *p, int d, int imm) { E(p, I(BPF_ALU64|BPF_MOV|BPF_K, d, 0, 0, imm)); }
static void alu(struct prog *p, int op, int d, int imm) { E(p, I(BPF_ALU64|op|BPF_K, d, 0, 0, imm)); }
static void alu_x(struct prog *p, int op, int d, int s) { E(p, I(BPF_ALU64|op|BPF_X, d, s, 0, 0)); }

static int load_rawtp(struct prog *p, const char *tag) {
    static char log[1 << 20];
    memset(log, 0, sizeof log);
    struct attr_prog_load2 a;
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

static int raw_tp_open(const char *name, int prog_fd) {
    struct attr_rawtp a;
    memset(&a, 0, sizeof a);
    a.name = (u64)(uintptr_t)name;
    a.prog_fd = (u32)prog_fd;
    return bpf_call(CMD_RAW_TP_OPEN, &a, sizeof a);
}

/* ---- minimal BTF walker ---- */
struct btf_header_local {
    u16 magic; u8 version; u8 flags;
    u32 hdr_len, type_off, type_len, str_off, str_len;
};

static char *btf_buf; static size_t btf_total;

static int btf_load(void) {
    int fd = open("/sys/kernel/btf/vmlinux", O_RDONLY);
    if (fd < 0) { fprintf(stderr, "open btf: %s\n", strerror(errno)); return -1; }
    size_t cap = 1 << 20; btf_total = 0;
    btf_buf = malloc(cap);
    ssize_t rr;
    while ((rr = read(fd, btf_buf + btf_total, cap - btf_total)) > 0) {
        btf_total += (size_t)rr;
        if (btf_total == cap) { cap <<= 1; btf_buf = realloc(btf_buf, cap); }
    }
    close(fd);
    if (btf_total < 24) return -1;
    struct btf_header_local h;
    memcpy(&h, btf_buf, sizeof h);
    if (h.magic != 0xeb9f) { fprintf(stderr, "bad btf magic %x\n", h.magic); return -1; }
    return 0;
}

static u32 btf_func_id(const char *want) {
    if (!btf_buf && btf_load() != 0) return 0;
    struct btf_header_local h;
    memcpy(&h, btf_buf, sizeof h);
    const char *types = btf_buf + h.hdr_len + h.type_off;
    const char *strs = btf_buf + h.hdr_len + h.str_off;
    u32 off = 0, id = 1;
    while (off + 12 <= h.type_len) {
        u32 name_off, info, size_type;
        memcpy(&name_off, types + off, 4);
        memcpy(&info, types + off + 4, 4);
        memcpy(&size_type, types + off + 8, 4);
        u32 kind = (info >> 24) & 0x1f;
        u32 vlen = info & 0xffff;
        u32 extra = 0;
        switch (kind) {
        case 1: extra = 4; break;
        case 3: extra = 12; break;
        case 4: case 5: extra = 12 * vlen; break;
        case 6: extra = 8 * vlen; break;
        case 13: extra = 8 * vlen; break;
        case 14: extra = 4; break;
        case 15: extra = 12 * vlen; break;
        case 17: extra = 4; break;
        case 19: extra = 12 * vlen; break;
        default: extra = 0; break;
        }
        if (kind == 12) {
            const char *nm = (name_off < h.str_len) ? strs + name_off : "";
            if (strcmp(nm, want) == 0) return id;
        }
        off += 12 + extra;
        id++;
    }
    return 0;
}

static int attach_fmodret(struct prog *p, const char *fn, const char *tag) {
    static char log[65536];
    memset(log, 0, sizeof log);
    u32 bid = btf_func_id(fn);
    if (!bid) { fprintf(stderr, "fmodret %s: BTF id not found\n", fn); return -1; }
    struct attr_prog_load2 a;
    memset(&a, 0, sizeof a);
    a.prog_type = PROG_TYPE_TRACING;
    a.insn_cnt = (u32)p->n;
    a.insns = (u64)(uintptr_t)p->ins;
    a.license = (u64)(uintptr_t)"GPL";
    a.log_level = 1;
    a.log_size = sizeof log;
    a.log_buf = (u64)(uintptr_t)log;
    a.expected_attach_type = ATYPE_MODIFY_RETURN;
    a.attach_btf_id = bid;
    int pfd = bpf_call(CMD_PROG_LOAD, &a, sizeof a);
    if (pfd < 0) {
        fprintf(stderr, "fmodret %s load failed: %s\n%s\n", tag, strerror(errno), log);
        return -1;
    }
    struct attr_link_create lc;
    memset(&lc, 0, sizeof lc);
    lc.prog_fd = (u32)pfd;
    lc.target_fd = 0;
    lc.attach_type = ATYPE_MODIFY_RETURN;
    int lfd = bpf_call(CMD_LINK_CREATE, &lc, sizeof lc);
    if (lfd < 0) {
        fprintf(stderr, "fmodret %s link failed: %s\n", tag, strerror(errno));
        return -1;
    }
    printf("  EFF fmodret=%s btf=%u ok\n", tag, bid);
    fflush(stdout);
    return lfd;
}

static int attach_fexit(struct prog *p, const char *fn, const char *tag) {
    static char log[65536];
    memset(log, 0, sizeof log);
    u32 bid = btf_func_id(fn);
    if (!bid) { fprintf(stderr, "fexit %s: BTF id not found\n", fn); return -1; }
    struct attr_prog_load2 a;
    memset(&a, 0, sizeof a);
    a.prog_type = PROG_TYPE_TRACING;
    a.insn_cnt = (u32)p->n;
    a.insns = (u64)(uintptr_t)p->ins;
    a.license = (u64)(uintptr_t)"GPL";
    a.log_level = 1;
    a.log_size = sizeof log;
    a.log_buf = (u64)(uintptr_t)log;
    a.expected_attach_type = ATYPE_FEXIT;
    a.attach_btf_id = bid;
    int pfd = bpf_call(CMD_PROG_LOAD, &a, sizeof a);
    if (pfd < 0) {
        fprintf(stderr, "fexit %s load failed: %s\n%s\n", tag, strerror(errno), log);
        return -1;
    }
    struct attr_link_create lc;
    memset(&lc, 0, sizeof lc);
    lc.prog_fd = (u32)pfd;
    lc.target_fd = 0;
    lc.attach_type = ATYPE_FEXIT;
    int lfd = bpf_call(CMD_LINK_CREATE, &lc, sizeof lc);
    if (lfd < 0) {
        fprintf(stderr, "fexit %s link failed: %s\n", tag, strerror(errno));
        return -1;
    }
    printf("  EFF fexit=%s btf=%u ok\n", tag, bid);
    fflush(stdout);
    return lfd;
}

/* ---- raw tracepoint sys_enter: save user pointers ---- */
static int build_enter(int mc, int mr, int do_clock, int do_rand) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);
    ldx_dw(&p, 7, 6, 0);
    ldx_dw(&p, 2, 6, 8);
    int j_clock = -1, j_rand = -1, j_gtod = -1;
    if (do_clock) {
        j_clock = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, 228));
        j_gtod  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, 96));
    }
    if (do_rand)  j_rand  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 2, 0, 0, 318));
    int j_exit  = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    int l_clock = -1, l_rand = -1;
    if (do_clock) {
        l_clock = p.n;
        mov_imm(&p, 8, 104);            /* clock_gettime: tp = si (regs+104) */
        int j_to_body = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));
        int l_gtod = p.n;
        mov_imm(&p, 8, 112);            /* gettimeofday: tv = di (regs+112) */
        int l_body = p.n;
        p.ins[j_to_body].off = (s16)(l_body - j_to_body - 1);
        p.ins[j_gtod].off    = (s16)(l_gtod - j_gtod - 1);
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu_x(&p, BPF_ADD, 3, 8);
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

        int l_exit = p.n;
        mov_imm(&p, 0, 0);
        E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));

        p.ins[j_c0].off    = (s16)(l_exit  - j_c0    - 1);
        p.ins[j_c1].off    = (s16)(l_exit  - j_c1    - 1);
        p.ins[j_cdone].off = (s16)(l_exit  - j_cdone - 1);
        p.ins[j_clock].off = (s16)(l_clock - j_clock - 1);
    }
    if (do_rand) {
        l_rand = p.n;
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 112);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
        int j_r0 = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -24);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 104);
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

        p.ins[j_r0].off    = (s16)(l_exit  - j_r0    - 1);
        p.ins[j_r1].off    = (s16)(l_exit  - j_r1    - 1);
        p.ins[j_r2].off    = (s16)(l_exit  - j_r2    - 1);
        p.ins[j_rdone].off = (s16)(l_exit  - j_rdone - 1);
    }
    int l_exit = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j_exit].off = (s16)(l_exit - j_exit - 1);
    if (do_clock) p.ins[j_clock].off = (s16)(l_clock - j_clock - 1);
    if (do_rand)  p.ins[j_rand].off  = (s16)(l_rand  - j_rand  - 1);

    return load_rawtp(&p, "enter");
}

/* ---- raw tracepoint sys_exit: rewrite clock_gettime + getrandom ---- */
static int build_exit(int mc, int mr, int mctr, int mrt, int do_clock, int do_rand, int clk_fast) {
    struct prog p;
    memset(&p, 0, sizeof p);
    int ja_end[24], nja = 0;
    mov_reg(&p, 6, 1);
    ldx_dw(&p, 7, 6, 0);
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -40);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 120);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    ldx_dw(&p, 7, 10, -40);
    int j_clock = -1, j_gtod = -1, j_rand = -1;
    if (do_clock) {
        j_clock = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 228));
        j_gtod  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 96));
    }
    if (do_rand)  j_rand  = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 318));
    ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

    if (do_clock) {
        int l_clock = p.n;
        if (clk_fast) {
            ldx_dw(&p, 7, 6, 0);
            mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -48);
            mov_imm(&p, 2, 8);
            mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 104);
            E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
            ldx_dw(&p, 7, 10, -48);
        } else {
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mc);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 7, 0, 0);
        }
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mctr);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 8, 0, 0);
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
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));
        p.ins[j_clock].off = (s16)(l_clock - j_clock - 1);
    }
    if (do_clock) {
        /* gettimeofday(96): same virtual clock, struct timeval = (sec, usec) */
        int l_gtod = p.n;
        if (clk_fast) {
            ldx_dw(&p, 7, 6, 0);
            mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -48);
            mov_imm(&p, 2, 8);
            mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 112);
            E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
            ldx_dw(&p, 7, 10, -48);
        } else {
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mc);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 7, 0, 0);
        }
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mctr);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 8, 0, 0);
        mov_reg(&p, 9, 8);
        alu(&p, BPF_ADD, 9, 1);
        stx_dw(&p, 0, 9, 0);
        mov_reg(&p, 2, 8);
        alu(&p, BPF_DIV, 2, 1000);
        alu(&p, BPF_ADD, 2, 1700000000);
        mov_reg(&p, 3, 8);
        alu(&p, BPF_MOD, 3, 1000);
        alu(&p, BPF_MUL, 3, 1000);
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -24, 0));
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -16, 0));
        mov_reg(&p, 1, 7);
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -24);
        mov_imm(&p, 3, 16);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));
        p.ins[j_gtod].off = (s16)(l_gtod - j_gtod - 1);
    }
    if (do_rand) {
        int l_rand = p.n;
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mr);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 7, 0, 0);
        ldx_dw(&p, 8, 0, 8);
        int j_skip = E(&p, I(BPF_JMP|BPF_JLE|BPF_K, 8, 0, 0, 16));
        mov_imm(&p, 8, 16);
        int l_after = p.n;
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, 0));
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
        ld_map(&p, 1, mrt);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 9, 0, 0);
        mov_reg(&p, 2, 9);
        alu(&p, BPF_ADD, 2, 1);
        stx_dw(&p, 0, 2, 0);
        mov_reg(&p, 2, 9);
        lddw(&p, 4, 0xbf58476d1ce4e5b9ULL); alu_x(&p, BPF_MUL, 2, 4);
        lddw(&p, 4, 0x94d049bb133111ebULL); alu_x(&p, BPF_ADD, 2, 4);
        mov_reg(&p, 3, 9);
        lddw(&p, 4, 0x2545F4914F6CDD1DULL); alu_x(&p, BPF_MUL, 3, 4);
        lddw(&p, 4, 0x123456789abcdefULL);  alu_x(&p, BPF_ADD, 3, 4);
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -32, 0));
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -24, 0));
        mov_reg(&p, 1, 7);
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -32);
        mov_reg(&p, 3, 8);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));
        ja_end[nja++] = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));
        p.ins[j_rand].off  = (s16)(l_rand - j_rand - 1);
        p.ins[j_skip].off  = (s16)(l_after - j_skip - 1);
    }
    int l_exit = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    for (int i = 0; i < nja; i++)
        p.ins[ja_end[i]].off = (s16)(l_exit - ja_end[i] - 1);
    return load_rawtp(&p, "exit");
}

/* clock fexit hook: runs only on __x64_sys_clock_gettime / __x64_sys_gettimeofday
 * (BTF writing the virtual ts/tv), no per-syscall raw tracepoint program. */
static int build_clock_fexit(int mctr, int ptr_off, int usec) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);                                   /* ctx = u64 args[] */
    ldx_dw(&p, 7, 6, 0);                                 /* regs pointer (args[0]) */
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, ptr_off);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    ldx_dw(&p, 7, 10, -16);                              /* r7 = user ts/tv pointer */
    int j_u = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mctr);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_m = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 8, 0, 0);
    mov_reg(&p, 9, 8);
    alu(&p, BPF_ADD, 9, 1);
    stx_dw(&p, 0, 9, 0);
    mov_reg(&p, 2, 8);
    alu(&p, BPF_DIV, 2, 1000);
    alu(&p, BPF_ADD, 2, 1700000000);
    mov_reg(&p, 3, 8);
    alu(&p, BPF_MOD, 3, 1000);
    alu(&p, BPF_MUL, 3, usec ? 1000 : 1000000);
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -24, 0));
    E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 3, -16, 0));
    mov_reg(&p, 1, 7);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -24);
    mov_imm(&p, 3, 16);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_write_user));
    int l_exit = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j_u].off = (s16)(l_exit - j_u - 1);
    p.ins[j_m].off = (s16)(l_exit - j_m - 1);
    return attach_fexit(&p, usec ? "__x64_sys_gettimeofday" : "__x64_sys_clock_gettime",
                        usec ? "__x64_sys_gettimeofday" : "__x64_sys_clock_gettime");
}

/* fmod_ret on __x64_sys_time (the syscall boundary, not ktime_get_real_seconds):
 * returns 1700000000 + seed*1000 + n (map mtime, pre-increment).  The old hook
 * on ktime_get_real_seconds was the single most expensive piece (SPEED lane:
 * +0.70 us/op) because pwrite/pread also call it for file timestamps; this one
 * only runs on time(2).  The syscall body is skipped, so a non-NULL `time_t *`
 * argument is not written -- callers should use time(NULL) or clock_gettime
 * (which has its own raw-tracepoint rewrite); the old ktime hook filled *tloc
 * but cost every pwrite/pread. */

/* ================= fault-event engine (seed plan, shared/fault_core.h) ================= */

#define MAX_FAULTS 32
struct fev {
    u64 kind, at, until, a, b, c, fired, d;
};
/* kinds */
#define FK_CLOCK_JUMP 1
#define FK_NET_LOSS   2
#define FK_NET_DELAY  3
#define FK_DISK_ERRNO 4
#define FK_PROC_KILL  5
#define FK_PROC_PAUSE 6

static int map_update_raw(int fd, void *key, void *val, u64 flags) {
    struct attr_elem a;
    memset(&a, 0, sizeof a);
    a.map_fd = (u32)fd; a.key = (u64)(uintptr_t)key; a.value = (u64)(uintptr_t)val;
    a.flags = flags;
    return bpf_call(CMD_MAP_UPDATE_ELEM, &a, sizeof a);
}

static long long parse_num(const char *s) {
    if (!s) return 0;
    return strtoll(s, NULL, 0);
}
static int parse_errno_val(const char *s) {
    static const struct { const char *n; int v; } tab[] = {
        {"EPERM",1},{"ENOENT",2},{"EINTR",4},{"EIO",5},{"EBADF",9},{"EAGAIN",11},
        {"ENOMEM",12},{"EACCES",13},{"EEXIST",17},{"ENODEV",19},{"EINVAL",22},
        {"ENOSPC",28},{"EROFS",30},{"EPIPE",32},{"ENOTEMPTY",39},{"ECONNRESET",104},
        {"ETIMEDOUT",110},{"EDQUOT",122},{NULL,0}
    };
    for (int i = 0; tab[i].n; i++) if (!strcmp(s, tab[i].n)) return tab[i].v;
    return (int)parse_num(s);
}
static int parse_signal_val(const char *s) {
    static const struct { const char *n; int v; } tab[] = {
        {"SIGHUP",1},{"SIGINT",2},{"SIGQUIT",3},{"SIGABRT",6},{"SIGKILL",9},
        {"SIGUSR1",10},{"SIGSEGV",11},{"SIGUSR2",12},{"SIGPIPE",13},{"SIGTERM",15},{NULL,0}
    };
    for (int i = 0; tab[i].n; i++) if (!strcmp(s, tab[i].n)) return tab[i].v;
    return (int)parse_num(s);
}
static int parse_ops_val(const char *v) {
    char buf[96];
    snprintf(buf, sizeof buf, "%s", v);
    long m = 0;
    char *q = buf;
    while (q && *q) {
        char *c = strchr(q, ',');
        if (c) *c = 0;
        if (!strcmp(q, "write")) m |= 1;
        else if (!strcmp(q, "fsync")) m |= 2;
        else if (!strcmp(q, "open")) m |= 4;
        else if (!strcmp(q, "read")) m |= 8;
        else if (*q) m |= strtol(q, NULL, 0);
        q = c ? c + 1 : NULL;
    }
    return (int)(m ? m : 15);
}

/* Parse detsim seed plan lines (subset supported by the kernel lane). Returns
 * number of events; prints a warning for genuinely unsupported forms. */
static int parse_seed_plan(const char *path, struct fev *out) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "fault seed %s: %s\n", path, strerror(errno)); return -1; }
    char line[512];
    int n = 0;
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#'); if (h) *h = 0;
        char *save = NULL;
        char *op = strtok_r(line, " \t\r\n", &save);
        if (!op) continue;
        struct fev e; memset(&e, 0, sizeof e);
        e.at = 1; e.b = 15; /* default ops=15 */
        if (!strcmp(op, "clock.jump")) e.kind = FK_CLOCK_JUMP;
        else if (!strcmp(op, "net.loss")) e.kind = FK_NET_LOSS;
        else if (!strcmp(op, "net.delay")) e.kind = FK_NET_DELAY;
        else if (!strcmp(op, "disk.errno")) e.kind = FK_DISK_ERRNO;
        else if (!strcmp(op, "proc.kill")) e.kind = FK_PROC_KILL;
        else if (!strcmp(op, "proc.pause")) e.kind = FK_PROC_PAUSE;
        else { fprintf(stderr, "fault seed: event '%s' not supported in kernel lane, skipped\n", op); continue; }
        int skip = 0;
        while (1) {
            char *kv = strtok_r(NULL, " \t\r\n", &save);
            if (!kv) break;
            char *eq = strchr(kv, '=');
            if (!eq) continue;
            *eq = 0;
            const char *k = kv, *v = eq + 1;
            if (!strcmp(k, "at")) e.at = (u64)parse_num(v);
            else if (!strcmp(k, "until")) e.until = (u64)parse_num(v);
            else if (!strcmp(k, "ms")) e.a = (u64)parse_num(v);
            else if (!strcmp(k, "pct")) { if (e.kind == FK_DISK_ERRNO) e.d = (u64)parse_num(v); else e.a = (u64)parse_num(v); }
            else if (!strcmp(k, "errno")) e.a = (u64)parse_errno_val(v);
            else if (!strcmp(k, "ops")) e.b = (u64)parse_ops_val(v);
            else if (!strcmp(k, "count")) {
                if (e.kind == FK_PROC_KILL) e.b = (u64)parse_num(v);
                else e.c = (u64)parse_num(v);
            }
            else if (!strcmp(k, "signal")) e.c = (u64)parse_signal_val(v);
            else if (!strcmp(k, "actor")) e.a = (u64)parse_num(v);
            else if (!strcmp(k, "path")) {
                fprintf(stderr, "fault seed: path= filter not supported in kernel lane (event skipped)\n");
                skip = 1;
            }
        }
        if (skip) continue;
        if (n >= MAX_FAULTS) { fprintf(stderr, "fault seed: too many events\n"); break; }
        out[n++] = e;
    }
    fclose(f);
    return n;
}

struct jfx { int idx, lab; };
static void fxadd(struct jfx *fx, int *n, int idx, int lab) { fx[*n].idx = idx; fx[*n].lab = lab; (*n)++; }
static void ldx_b(struct prog *p, int dst, int src, int off) { E(p, I(BPF_LDX|BPF_B|BPF_MEM, dst, src, off, 0)); }

static void emit_roll(struct prog *p, u64 seed) {
    /* buffer: seed at fp-32, seq at fp-24; result h % 100 in r8 */
    lddw(p, 8, seed);
    E(p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 8, -32, 0));
    ldx_dw(p, 8, 10, -40);
    E(p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 8, -24, 0));
    lddw(p, 8, 0xcbf29ce484222325ULL);
    lddw(p, 9, 0x100000001b3ULL);
    for (int k = 0; k < 16; k++) {
        ldx_b(p, 2, 10, -32 + k);
        E(p, I(BPF_ALU64|BPF_XOR|BPF_X, 8, 2, 0, 0));
        E(p, I(BPF_ALU64|BPF_MUL|BPF_X, 8, 9, 0, 0));
    }
    alu(p, BPF_MOD, 8, 100);
}

/* ---- clean fault program builders ---- */
struct fprog { struct prog p; int lab[32]; int fx_i[1024], fx_l[1024], nfx; };
static void flab(struct fprog *f, int id) { f->lab[id] = f->p.n; }
static void fbr(struct fprog *f, int code, int dst, int src, int imm, int labid) {
    int i = E(&f->p, I(code, dst, src, 0, imm));
    f->fx_i[f->nfx] = i; f->fx_l[f->nfx] = labid; f->nfx++;
}
static void fja(struct fprog *f, int labid) { fbr(f, BPF_JMP|BPF_JA, 0, 0, 0, labid); }

enum { L_LOOP=0, L_NEXT, L_LCK, L_LNL, L_LND, L_LDK, L_LPK, L_LPP, L_END,
       L_SOCK_OK, L_ND_AFT, L_WOK, L_NL_OK, L_NL_44, L_NL_46, L_NL_LSET,
       L_DK_COK, L_DK_POK, L_DK_B8, L_DK_B1, L_DK_B2, L_DK_B4, L_DK_OPS, L_DK_STDOK,
       L_PK_COK, L_PK_HAS, L_END_ND, L_OUT, L_COUNT };

#define S_KEY (-4)
#define S_REGS (-16)
#define S_COMM (-32)
#define S_SEQ (-40)
#define S_I (-48)
#define S_A0 (-56)
#define S_A1 (-64)
#define S_A2 (-72)
#define S_RET (-88)
#define S_ACT (-96)
#define S_DELAY (-104)
#define S_NR (-112)

static int load_kprobe_prog(struct prog *p, const char *tag);
static void emit_lookup0(struct prog *p, int fd) {
    E(p, I(BPF_ST|BPF_W|BPF_MEM, 10, 0, -4, 0));
    mov_reg(p, 2, 10); alu(p, BPF_ADD, 2, -4);
    ld_map(p, 1, fd);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
}
static int build_fault_prog(int mfault, int mseq, int mact, int mctr, u64 seed) {
    struct fprog f;
    memset(&f, 0, sizeof f);
    struct prog *p = &f.p;
    for (int i = 0; i < 32; i++) f.lab[i] = -1;
    (void)mact;
    mov_reg(p, 6, 1);
    /* comm == "workload" prefix */
    mov_reg(p, 1, 10); alu(p, BPF_ADD, 1, S_COMM);
    mov_imm(p, 2, 16);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, 16));
    ldx_dw(p, 7, 10, S_COMM);
    lddw(p, 8, 0x64616f6c6b726f77ULL);
    fbr(&f, BPF_JMP|BPF_JNE|BPF_X, 7, 8, 0, L_OUT);
    /* seq = ++mseq */
    emit_lookup0(p, mseq);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, L_OUT);
    ldx_dw(p, 7, 0, 0);
    mov_reg(p, 8, 7); alu(p, BPF_ADD, 8, 1);
    stx_dw(p, 0, 8, 0);
    stx_dw(p, 10, 8, S_SEQ);
    /* args */
    ldx_dw(p, 7, 6, 0);
    stx_dw(p, 10, 7, S_REGS);
    mov_reg(p, 1, 10); alu(p, BPF_ADD, 1, S_A0); mov_imm(p, 2, 8);
    mov_reg(p, 3, 7); alu(p, BPF_ADD, 3, 112);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, L_OUT);
    mov_reg(p, 1, 10); alu(p, BPF_ADD, 1, S_A1); mov_imm(p, 2, 8);
    mov_reg(p, 3, 7); alu(p, BPF_ADD, 3, 104);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    mov_reg(p, 1, 10); alu(p, BPF_ADD, 1, S_A2); mov_imm(p, 2, 8);
    mov_reg(p, 3, 7); alu(p, BPF_ADD, 3, 96);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    ldx_dw(p, 7, 6, 8);
    stx_dw(p, 10, 7, S_NR);
    E(p, I(BPF_ST|BPF_DW|BPF_MEM, 10, 0, S_ACT, 0));
    E(p, I(BPF_ST|BPF_DW|BPF_MEM, 10, 0, S_RET, 0));
    E(p, I(BPF_ST|BPF_DW|BPF_MEM, 10, 0, S_DELAY, 0));
    E(p, I(BPF_ST|BPF_DW|BPF_MEM, 10, 0, S_I, 0));

    flab(&f, L_LOOP);
    ldx_dw(p, 7, 10, S_I);
    fbr(&f, BPF_JMP|BPF_JGE|BPF_K, 7, 0, MAX_FAULTS, L_END);
    E(p, I(BPF_STX|BPF_W|BPF_MEM, 10, 7, S_KEY, 0));
    mov_reg(p, 2, 10); alu(p, BPF_ADD, 2, S_KEY);
    ld_map(p, 1, mfault);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, L_END);
    mov_reg(p, 7, 0);
    ldx_dw(p, 8, 7, 0);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_END);
    KF_BPF_WINDOW(p, f, S_SEQ, 8, 16, L_NEXT, L_WOK);
    ldx_dw(p, 8, 7, 0);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 1, L_LCK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 2, L_LNL);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 3, L_LND);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 4, L_LDK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 5, L_LPK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 6, L_LPP);
    fja(&f, L_NEXT);

    /* clock.jump */
    flab(&f, L_LCK);
    ldx_dw(p, 8, 7, 48);
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 8, 0, 0, L_NEXT);
    mov_imm(p, 8, 1);
    stx_dw(p, 7, 8, 48);
    ldx_dw(p, 9, 7, 24);
    emit_lookup0(p, mctr);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, L_NEXT);
    ldx_dw(p, 8, 0, 0);
    alu_x(p, BPF_ADD, 8, 9);
    stx_dw(p, 0, 8, 0);
    fja(&f, L_NEXT);

    /* net.delay */
    flab(&f, L_LND);
    ldx_dw(p, 8, 10, S_NR);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 44, L_SOCK_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 45, L_SOCK_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 46, L_SOCK_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 47, L_SOCK_OK);
    fja(&f, L_NEXT);
    flab(&f, L_SOCK_OK);
    ldx_dw(p, 8, 7, 48);
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 8, 0, 0, L_ND_AFT);
    mov_imm(p, 8, 1);
    stx_dw(p, 7, 8, 48);
    flab(&f, L_ND_AFT);
    ldx_dw(p, 9, 7, 24);
    stx_dw(p, 10, 9, S_DELAY);
    fja(&f, L_NEXT);

    /* net.loss */
    flab(&f, L_LNL);
    ldx_dw(p, 8, 10, S_NR);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 44, L_NL_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 45, L_NL_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 46, L_NL_OK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 47, L_NL_OK);
    fja(&f, L_NEXT);
    flab(&f, L_NL_OK);
    ldx_dw(p, 8, 7, 24);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_NEXT);
    emit_roll(p, seed);
    ldx_dw(p, 9, 7, 24);
    fbr(&f, BPF_JMP|BPF_JGE|BPF_X, 8, 9, 0, L_NEXT);
    ldx_dw(p, 8, 10, S_NR);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 44, L_NL_44);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 46, L_NL_46);
    lddw(p, 8, (u64)-11LL);
    fja(&f, L_NL_LSET);
    flab(&f, L_NL_44);
    ldx_dw(p, 8, 10, S_A2);
    fja(&f, L_NL_LSET);
    flab(&f, L_NL_46);
    mov_imm(p, 8, 0);
    flab(&f, L_NL_LSET);
    mov_imm(p, 9, 1); stx_dw(p, 10, 9, S_ACT);
    stx_dw(p, 10, 8, S_RET);
    mov_imm(p, 9, 1); stx_dw(p, 7, 9, 48);
    fja(&f, L_NEXT);

    /* disk.errno */
    flab(&f, L_LDK);
    ldx_dw(p, 8, 7, 24);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_NEXT);
    KF_BPF_COUNT(p, f, 40, 48, L_NEXT, L_DK_COK);
    KF_BPF_PCT(p, f, seed, 56, L_NEXT, L_DK_POK);
    ldx_dw(p, 8, 10, S_NR);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_DK_B8);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 17, L_DK_B8);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 1, L_DK_B1);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 18, L_DK_B1);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 74, L_DK_B2);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 75, L_DK_B2);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 277, L_DK_B2);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 2, L_DK_B4);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 257, L_DK_B4);
    fja(&f, L_NEXT);
    flab(&f, L_DK_B8); mov_imm(p, 9, 8); fja(&f, L_DK_OPS);
    flab(&f, L_DK_B1); mov_imm(p, 9, 1); fja(&f, L_DK_OPS);
    flab(&f, L_DK_B2); mov_imm(p, 9, 2); fja(&f, L_DK_OPS);
    flab(&f, L_DK_B4); mov_imm(p, 9, 4);
    flab(&f, L_DK_OPS);
    ldx_dw(p, 8, 7, 32);           /* ops */
    alu_x(p, BPF_AND, 8, 9);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 0, L_NEXT);
    ldx_dw(p, 8, 10, S_NR);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 2, L_DK_STDOK);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 8, 0, 257, L_DK_STDOK);
    ldx_dw(p, 8, 10, S_A0);
    fbr(&f, BPF_JMP|BPF_JLE|BPF_K, 8, 0, 2, L_NEXT);
    flab(&f, L_DK_STDOK);
    ldx_dw(p, 8, 7, 24);           /* errno */
    mov_imm(p, 9, 0);
    alu_x(p, BPF_SUB, 9, 8);
    mov_imm(p, 8, 1); stx_dw(p, 10, 8, S_ACT);
    stx_dw(p, 10, 9, S_RET);
    ldx_dw(p, 8, 7, 48); alu(p, BPF_ADD, 8, 1); stx_dw(p, 7, 8, 48);
    fja(&f, L_NEXT);

    /* proc.kill */
    flab(&f, L_LPK);
    ldx_dw(p, 8, 7, 24);           /* actor */
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 8, 0, 0, L_NEXT);
    KF_BPF_COUNT(p, f, 32, 48, L_NEXT, L_PK_COK);
    ldx_dw(p, 1, 7, 40);           /* signal */
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 1, 0, 0, L_PK_HAS);
    mov_imm(p, 1, 9);
    flab(&f, L_PK_HAS);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, 109 /*send_signal*/));
    ldx_dw(p, 8, 7, 48); alu(p, BPF_ADD, 8, 1); stx_dw(p, 7, 8, 48);
    fja(&f, L_NEXT);

    /* proc.pause */
    flab(&f, L_LPP);
    ldx_dw(p, 8, 7, 24);
    fbr(&f, BPF_JMP|BPF_JNE|BPF_K, 8, 0, 0, L_NEXT);
    ldx_dw(p, 9, 7, 16);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 9, 0, 0, L_NEXT);
    emit_lookup0(p, mseq);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, L_NEXT);
    ldx_dw(p, 9, 7, 16);
    stx_dw(p, 0, 9, 0);
    stx_dw(p, 10, 9, S_SEQ);
    mov_imm(p, 8, 1); stx_dw(p, 7, 8, 48);
    fja(&f, L_NEXT);

    flab(&f, L_NEXT);
    ldx_dw(p, 8, 10, S_I);
    alu(p, BPF_ADD, 8, 1);
    stx_dw(p, 10, 8, S_I);
    fja(&f, L_LOOP);

    flab(&f, L_END);
    ldx_dw(p, 9, 10, S_DELAY);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 9, 0, 0, L_END_ND);
    emit_lookup0(p, mctr);
    fbr(&f, BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, L_END_ND);
    ldx_dw(p, 8, 0, 0);
    alu_x(p, BPF_ADD, 8, 9);
    stx_dw(p, 0, 8, 0);
    flab(&f, L_END_ND);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_get_current_pid_tgid));
    E(p, I(BPF_STX|BPF_W|BPF_MEM, 10, 0, S_KEY, 0));
    mov_reg(p, 2, 10); alu(p, BPF_ADD, 2, S_KEY);
    mov_reg(p, 3, 10); alu(p, BPF_ADD, 3, S_ACT);
    mov_imm(p, 4, 0);
    ld_map(p, 1, mact);
    E(p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_update_elem));
    flab(&f, L_OUT);
    mov_imm(p, 0, 0);
    E(p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));

    for (int i = 0; i < f.nfx; i++) {
        int l = f.fx_l[i];
        if (f.lab[l] < 0) continue;
        p->ins[f.fx_i[i]].off = (s16)(f.lab[l] - f.fx_i[i] - 1);
    }
    return load_rawtp(&f.p, "fault_enter");
}

static int build_override_prog(int mact) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_get_current_pid_tgid));
    E(&p, I(BPF_STX|BPF_W|BPF_MEM, 10, 0, -4, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    ld_map(&p, 1, mact);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j0 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 0, 0);
    int j1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 0));
    ldx_dw(&p, 8, 0, 8);
    mov_reg(&p, 1, 6);
    mov_reg(&p, 2, 8);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_override_return));
    int out = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j0].off = (s16)(out - j0 - 1);
    p.ins[j1].off = (s16)(out - j1 - 1);
    return load_kprobe_prog(&p, "fault_override");
}

static int build_override_fmodret(int mact, const char *fn) {
    struct prog p;
    memset(&p, 0, sizeof p);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_get_current_pid_tgid));
    E(&p, I(BPF_STX|BPF_W|BPF_MEM, 10, 0, -4, 0));
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    ld_map(&p, 1, mact);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j0 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 0, 0);
    int j1 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 0));
    ldx_dw(&p, 0, 0, 8);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    int out = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j0].off = (s16)(out - j0 - 1);
    p.ins[j1].off = (s16)(out - j1 - 1);
    return attach_fmodret(&p, fn, fn);
}
static int build_ktime_prog(int mtime) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);
    E(&p, I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0));
    ld_map(&p, 1, mtime);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
    int j_null = p.n;
    E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 3, 0, 0);
    mov_reg(&p, 4, 3);
    alu(&p, BPF_ADD, 4, 1);
    stx_dw(&p, 0, 4, 0);
    mov_reg(&p, 0, 3);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    int out = p.n;
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    p.ins[j_null].off = (s16)(out - j_null - 1);
    return attach_fmodret(&p, "__x64_sys_time", "__x64_sys_time");
}

static int build_skip_prog(const char *fn, const char *tag) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_imm(&p, 0, 1);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    return attach_fmodret(&p, fn, tag);
}

/* ---- kprobe + bpf_override_return sleep effect (TMR-1) ----
 * __x64_sys_clock_nanosleep / __x64_sys_nanosleep: skip the real hrtimer sleep
 * (return 0) AND advance the shared virtual clock map (mctr) by the requested
 * duration (relative) or up to the deadline (clock_nanosleep TIMER_ABSTIME).
 * mask bit 8 = skip + advance; mask bit 16 = skip WITHOUT advance (negative knob). */
static int kprobe_type_id(void) {
    int fd = open("/sys/bus/event_source/devices/kprobe/type", O_RDONLY);
    if (fd < 0) return -1;
    char b[16];
    memset(b, 0, sizeof b);
    ssize_t r = read(fd, b, sizeof b - 1);
    (void)r;
    close(fd);
    return atoi(b);
}

static int load_kprobe_prog(struct prog *p, const char *tag) {
    static char log[1 << 20];
    memset(log, 0, sizeof log);
    struct attr_prog_load2 a;
    memset(&a, 0, sizeof a);
    a.prog_type = PROG_TYPE_KPROBE;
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

static int attach_kprobe(const char *fn, int prog_fd, const char *tag) {
    struct perf_event_attr_local pe;
    memset(&pe, 0, sizeof pe);
    pe.type = (u32)kprobe_type_id();
    pe.size = sizeof(pe);
    pe.config = 0;
    pe.config1 = (u64)(uintptr_t)fn;
    pe.sample_period = 1;
    pe.wakeup_events = 1;
    pe.flags = 1; /* disabled */
    int fd = (int)syscall(298 /* SYS_perf_event_open */, &pe, -1, 0, -1, 8 /* CLOEXEC */);
    if (fd < 0) { fprintf(stderr, "perf_event_open %s failed: %s\n", tag, strerror(errno)); return -1; }
    if (ioctl(fd, PERF_EVENT_IOC_SET_BPF, (u32)prog_fd) < 0) {
        fprintf(stderr, "IOC_SET_BPF %s failed: %s\n", tag, strerror(errno)); return -1;
    }
    if (ioctl(fd, PERF_EVENT_IOC_ENABLE, 0) < 0) {
        fprintf(stderr, "IOC_ENABLE %s failed: %s\n", tag, strerror(errno)); return -1;
    }
    printf("  EFF kprobe=%s ok\n", tag);
    fflush(stdout);
    return fd;
}

/* which: 0=nanosleep, 1=clock_nanosleep; do_adv=1: advance virtual clock */
static int build_sleep_prog(int mctr, int which, int do_adv) {
    struct prog p;
    memset(&p, 0, sizeof p);
    mov_reg(&p, 6, 1);                                     /* r6 = kprobe ctx */
    /* rdi of the syscall wrapper = pointer to the syscall pt_regs */
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -8);
    mov_imm(&p, 2, 8);
    mov_reg(&p, 3, 6); alu(&p, BPF_ADD, 3, 112);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
    int j_err[8], nja = 0;
    j_err[nja++] = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    ldx_dw(&p, 7, 10, -8);                                 /* r7 = syscall pt_regs* */

    if (which == 1) {
        /* flags at regs->si (104), rqtp at regs->dx (96) */
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -16);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 104);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
        j_err[nja++] = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -24);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 96);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
        j_err[nja++] = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    } else {
        E(&p, I(BPF_ST|BPF_DW|BPF_MEM, 10, 0, -16, 0));     /* flags = 0 */
        mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -24);
        mov_imm(&p, 2, 8);
        mov_reg(&p, 3, 7); alu(&p, BPF_ADD, 3, 112);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_kernel));
        j_err[nja++] = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));
    }
    ldx_dw(&p, 7, 10, -24);                                /* r7 = rqtp user ptr */
    j_err[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 7, 0, 0, 0));
    /* read user timespec (16 bytes) */
    mov_reg(&p, 1, 10); alu(&p, BPF_ADD, 1, -48);
    mov_imm(&p, 2, 16);
    mov_reg(&p, 3, 7);
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_probe_read_user));
    j_err[nja++] = E(&p, I(BPF_JMP|BPF_JNE|BPF_K, 0, 0, 0, 0));

    int l_override = -1;
    if (do_adv) {
        ldx_dw(&p, 7, 10, -48);                            /* r7 = tv_sec */
        ldx_dw(&p, 8, 10, -40);                            /* r8 = tv_nsec */
        ldx_dw(&p, 9, 10, -16);                            /* r9 = flags */
        int j_abs = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 9, 0, 0, 1)); /* flags == TIMER_ABSTIME? */

        /* relative: delta = sec*1000 + ceil(nsec/1e6) */
        mov_reg(&p, 2, 7); alu(&p, BPF_MUL, 2, 1000);
        mov_reg(&p, 3, 8); alu(&p, BPF_ADD, 3, 999999);
        alu(&p, BPF_DIV, 3, 1000000);
        alu_x(&p, BPF_ADD, 2, 3);                           /* r2 = delta ticks */
        int j_rel_done = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));

        /* absolute: deadline = (sec - 1700000000)*1000 + nsec/1e6 */
        int l_abs = p.n;
        p.ins[j_abs].off = (s16)(l_abs - j_abs - 1);
        mov_reg(&p, 2, 7);
        lddw(&p, 4, 1700000000ULL); alu_x(&p, BPF_SUB, 2, 4);
        alu(&p, BPF_MUL, 2, 1000);
        mov_reg(&p, 3, 8); alu(&p, BPF_DIV, 3, 1000000);
        alu_x(&p, BPF_ADD, 2, 3);                           /* r2 = deadline ticks */
        int l_rel_done = p.n;
        p.ins[j_rel_done].off = (s16)(l_rel_done - j_rel_done - 1);
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 10, 2, -56, 0));    /* save delta/deadline */

        /* lookup mctr and update */
        E(&p, I(BPF_ST|BPF_W|BPF_MEM, 10, 0, -4, 0));
        mov_reg(&p, 2, 10); alu(&p, BPF_ADD, 2, -4);        /* r2 = &key */
        ld_map(&p, 1, mctr);
        E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem));
        j_err[nja++] = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0));
        ldx_dw(&p, 8, 0, 0);                                /* r8 = cur ticks */
        ldx_dw(&p, 9, 10, -16);                             /* r9 = flags (from stack) */
        ldx_dw(&p, 2, 10, -56);                             /* r2 = delta/deadline */
        /* if absolute: new = max(cur, deadline); else new = cur + delta */
        int j_abs2 = E(&p, I(BPF_JMP|BPF_JEQ|BPF_K, 9, 0, 0, 1));
        alu_x(&p, BPF_ADD, 8, 2);                           /* relative: cur + delta */
        int j_set = E(&p, I(BPF_JMP|BPF_JA, 0, 0, 0, 0));
        int l_abs2 = p.n;
        p.ins[j_abs2].off = (s16)(l_abs2 - j_abs2 - 1);
        int j_le = E(&p, I(BPF_JMP|BPF_JLE|BPF_X, 2, 8, 0, 0)); /* if deadline <= cur skip */
        mov_reg(&p, 8, 2);
        int l_set = p.n;
        p.ins[j_set].off = (s16)(l_set - j_set - 1);
        p.ins[j_le].off = (s16)(l_set - j_le - 1);
        E(&p, I(BPF_STX|BPF_DW|BPF_MEM, 0, 8, 0, 0));       /* store new ticks */
    }
    l_override = p.n;
    for (int i = 0; i < nja; i++)
        p.ins[j_err[i]].off = (s16)(l_override - j_err[i] - 1);
    mov_reg(&p, 1, 6);                                     /* r1 = ctx */
    mov_imm(&p, 2, 0);                                     /* return 0 */
    E(&p, I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_override_return));
    mov_imm(&p, 0, 0);
    E(&p, I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0));
    return load_kprobe_prog(&p, which ? "clock_nanosleep" : "nanosleep");
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <seed> <mask> -- cmd [args...]\n", argv[0]);
        return 2;
    }
    u64 seed = strtoull(argv[1], NULL, 0);
    u64 mask = strtoull(argv[2], NULL, 0);
    int ci = 3;
    const char *faultfile = NULL;
    if (ci < argc && strcmp(argv[ci], "--") != 0) { faultfile = argv[ci]; ci++; }
    if (ci < argc && strcmp(argv[ci], "--") == 0) ci++;
    if (ci >= argc) { fprintf(stderr, "no command\n"); return 2; }

    printf("EFF_ATTACH seed=%llu mask=%llu\n", (unsigned long long)seed, (unsigned long long)mask);
    fflush(stdout);

    struct fev plan[MAX_FAULTS];
    int nf = 0;
    if (faultfile) {
        int r = parse_seed_plan(faultfile, plan);
        if (r < 0) return 1;
        nf = r;
    }
    if (faultfile) printf("EFF_FAULTS n=%d file=%s\n", nf, faultfile);

    int mc = -1, mr = -1, mctr = -1, mrt = -1, mtime = -1;
    int links[64]; int nl = 0;

    if (eff_need_tick_map(mask) || nf > 0) {
        mctr = map_create(MAP_ARRAY, 4, 8, 1);
        if (mctr < 0) return 1;
        map_update(mctr, 0, seed * 1000000ULL);
    }
    if (eff_mask_clock(mask)) {
        mc = map_create(MAP_ARRAY, 4, 16, 1);
        if (mc < 0) return 1;
    }
    if (eff_mask_rng(mask)) {
        mr = map_create(MAP_ARRAY, 4, 16, 1);
        mrt = map_create(MAP_ARRAY, 4, 8, 1);
        if (mr < 0 || mrt < 0) return 1;
        map_update(mrt, 0, seed * 0x9e3779b97f4a7c15ULL + 1);
    }
    if (eff_mask_time(mask)) {
        mtime = map_create(MAP_ARRAY, 4, 8, 1);
        if (mtime < 0) return 1;
        map_update(mtime, 0, 1700000000ULL + (seed % 1000ULL) * 1000ULL);
    }
    int clk_fast = (mask & EFF_MASK_CLKFAST) != 0;
    if (eff_mask_clock(mask) && (mask & EFF_MASK_CLKFEXIT)) {
        int l1 = build_clock_fexit(mctr, 104, 0);
        int l2 = build_clock_fexit(mctr, 112, 1);
        if (l1 < 0 || l2 < 0) return 1;
    } else if (eff_mask_clock(mask)) {
        int px = build_exit(mc, mr, mctr, mrt, 1, 0, clk_fast);
        if (px < 0) return 1;
        if (!clk_fast) {
            int pe = build_enter(mc, mr, 1, 0);
            if (pe < 0) return 1;
            int le = raw_tp_open("sys_enter", pe);
            if (le < 0) { fprintf(stderr, "raw_tp_open: %s\n", strerror(errno)); return 1; }
        }
        int lx = raw_tp_open("sys_exit", px);
        if (lx < 0) { fprintf(stderr, "raw_tp_open: %s\n", strerror(errno)); return 1; }
    }
    if (eff_mask_rng(mask)) {
        int pe = build_enter(mc, mr, 0, 1);
        int px = build_exit(mc, mr, mctr, mrt, 0, 1, 0);
        if (pe < 0 || px < 0) return 1;
        int le = raw_tp_open("sys_enter", pe);
        int lx = raw_tp_open("sys_exit", px);
        if (le < 0 || lx < 0) { fprintf(stderr, "raw_tp_open: %s\n", strerror(errno)); return 1; }
    }
    if (eff_mask_time(mask)) {
        int l = build_ktime_prog(mtime);
        if (l < 0) return 1;
        links[nl++] = l;
    }
    if (eff_attach_sleep(mask)) {
        int adv = eff_sleep_advances(mask);
        int p1 = build_sleep_prog(mctr, 1, adv);
        int p2 = build_sleep_prog(mctr, 0, adv);
        if (p1 < 0 || p2 < 0) return 1;
        int k1 = attach_kprobe("__x64_sys_clock_nanosleep", p1, "clock_nanosleep");
        int k2 = attach_kprobe("__x64_sys_nanosleep", p2, "nanosleep");
        if (k1 < 0 || k2 < 0) return 1;
        links[nl++] = k1; links[nl++] = k2;
    }
    if (nf > 0) {
        int mfault = map_create(MAP_ARRAY, 4, 64, MAX_FAULTS);
        int mseq = map_create(MAP_ARRAY, 4, 8, 1);
        int mact = map_create(1 /*HASH*/, 4, 16, 128);
        if (mfault < 0 || mseq < 0 || mact < 0) return 1;
        for (int i = 0; i < nf; i++) {
            u32 k = (u32)i;
            if (map_update_raw(mfault, &k, &plan[i], 0) != 0) {
                fprintf(stderr, "mfault update failed: %s\n", strerror(errno));
                return 1;
            }
        }
        int pf = build_fault_prog(mfault, mseq, mact, mctr, seed);
        if (pf < 0) return 1;
        int lf = raw_tp_open("sys_enter", pf);
        if (lf < 0) { fprintf(stderr, "fault raw_tp_open: %s\n", strerror(errno)); return 1; }
        static const char *fsys[] = {
            "__x64_sys_read", "__x64_sys_write", "__x64_sys_pread64", "__x64_sys_pwrite64",
            "__x64_sys_fsync", "__x64_sys_fdatasync",
            "__x64_sys_open", "__x64_sys_openat",
            "__x64_sys_sendto", "__x64_sys_recvfrom", "__x64_sys_sendmsg", "__x64_sys_recvmsg",
            NULL
        };
        for (int i = 0; fsys[i]; i++) {
            int fd = build_override_fmodret(mact, fsys[i]);
            if (fd < 0) { fprintf(stderr, "WARN fault fmodret %s not attached (skipped)\n", fsys[i]); continue; }
            links[nl++] = fd;
        }
    }
    fflush(stdout);

    pid_t pid = fork();
    if (pid == 0) {
        execvp(argv[ci], &argv[ci]);
        perror("execvp");
        _exit(127);
    }
    int st = 0;
    waitpid(pid, &st, 0);
    printf("EFF_DONE status=%d\n", st);
    fflush(stdout);
    return 0;
}

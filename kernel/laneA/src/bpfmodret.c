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

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t s16; typedef int32_t s32;

struct bpf_insn { u8 code; u8 dst_reg:4; u8 src_reg:4; s16 off; s32 imm; };
#define I(code_, dst_, src_, off_, imm_) \
    ((struct bpf_insn){.code = (code_), .dst_reg = (dst_), .src_reg = (src_), .off = (off_), .imm = (imm_)})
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
#define BPF_MOV 0xb0
#define BPF_JEQ 0x10
#define BPF_CALL 0x80
#define BPF_EXIT 0x90
#define BPF_PSEUDO_MAP_FD 1

#define CMD_MAP_CREATE 0
#define CMD_PROG_LOAD 5
#define CMD_LINK_CREATE 28
#define MAP_ARRAY 2
#define PROG_TYPE_TRACING 26
#define ATYPE_MODIFY_RETURN 26
#define FN_map_lookup_elem 1

#ifndef SYS_bpf
#define SYS_bpf 321
#endif
#ifndef SYS_time
#define SYS_time 201
#endif

static int bpf_call(int cmd, void *attr, unsigned size) {
    return (int)syscall(SYS_bpf, cmd, attr, size);
}

struct attr_map { u32 map_type, key_size, value_size, max_entries; };

static int map_create(u32 type, u32 ksz, u32 vsz, u32 max) {
    struct attr_map a;
    memset(&a, 0, sizeof a);
    a.map_type = type; a.key_size = ksz; a.value_size = vsz; a.max_entries = max;
    return bpf_call(CMD_MAP_CREATE, &a, sizeof a);
}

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

/* ---- minimal BTF walker: find BTF id of a function by name ---- */
struct btf_header_local {
    u16 magic; u8 version; u8 flags;
    u32 hdr_len, type_off, type_len, str_off, str_len;
};

static u32 btf_func_id(const char *want) {
    int fd = open("/sys/kernel/btf/vmlinux", O_RDONLY);
    if (fd < 0) { fprintf(stderr, "open btf: %s\n", strerror(errno)); return 0; }
    size_t cap = 1 << 20, total = 0;
    char *buf = malloc(cap);
    ssize_t rr;
    while ((rr = read(fd, buf + total, cap - total)) > 0) {
        total += (size_t)rr;
        if (total == cap) { cap <<= 1; buf = realloc(buf, cap); }
    }
    close(fd);
    if (total < 24) { fprintf(stderr, "btf too small: %zu\n", total); free(buf); return 0; }
    struct btf_header_local h;
    memcpy(&h, buf, sizeof h);
    fprintf(stderr, "btf size=%zu magic=%x hdr_len=%u type_len=%u str_len=%u\n", total, h.magic, h.hdr_len, h.type_len, h.str_len);
    if (h.magic != 0xeb9f) { fprintf(stderr, "bad btf magic %x\n", h.magic); free(buf); return 0; }
    const char *types = buf + h.hdr_len + h.type_off;
    const char *strs = buf + h.hdr_len + h.str_off;
    u32 off = 0, id = 1;
    u32 nfunc = 0, nkind_seen = 0; const char *sample[3] = {0,0,0}; int nsample = 0;
    while (off + 12 <= h.type_len) {
        u32 name_off, info, size_type;
        memcpy(&name_off, types + off, 4);
        memcpy(&info, types + off + 4, 4);
        memcpy(&size_type, types + off + 8, 4);
        u32 kind = (info >> 24) & 0x1f;
        u32 vlen = info & 0xffff;
        u32 extra = 0;
        switch (kind) {
        case 1: extra = 4; break;                 /* INT */
        case 3: extra = 12; break;                /* ARRAY */
        case 4: case 5: extra = 12 * vlen; break; /* STRUCT/UNION */
        case 6: extra = 8 * vlen; break;          /* ENUM */
        case 13: extra = 8 * vlen; break;         /* FUNC_PROTO */
        case 14: extra = 4; break;                /* VAR */
        case 15: extra = 12 * vlen; break;        /* DATASEC */
        case 17: extra = 4; break;                /* DECL_TAG */
        case 19: extra = 12 * vlen; break;        /* ENUM64 */
        default: extra = 0; break;
        }
        if (kind == 12) {
            nfunc++;
            const char *nm = (name_off < h.str_len) ? strs + name_off : "";
            if (nsample < 3 && strncmp(nm, "ktime_get", 9) == 0) sample[nsample++] = nm;
            if (name_off < h.str_len && strcmp(nm, want) == 0) {
                free(buf);
                return id;
            }
        }
        nkind_seen++;
        off += 12 + extra;
        id++;
    }
    fprintf(stderr, "btf diag: parsed %u types (%u funcs), type_len=%u, off=%u, sample=%s,%s,%s\n",
            nkind_seen, nfunc, h.type_len, off, sample[0]?sample[0]:"-", sample[1]?sample[1]:"-", sample[2]?sample[2]:"-");
    free(buf);
    return 0;
}

static u64 rdtsc(void) {
    unsigned lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((u64)hi << 32) | lo;
}

int main(void) {
    printf("=== bpfmodret (fmod_ret on ktime_get_real_seconds) ===\n");
    printf("before: syscall(SYS_time)=%lld  clock_gettime=%lld\n", (long long)syscall(SYS_time, 0),
           (long long)({ struct timespec t; clock_gettime(CLOCK_REALTIME, &t); t.tv_sec; }));

    u32 btf_id = btf_func_id("ktime_get_real_seconds");
    printf("btf id of ktime_get_real_seconds = %u\n", btf_id);
    if (!btf_id) return 1;

    int ctr = map_create(MAP_ARRAY, 4, 8, 1);
    if (ctr < 0) { printf("map create failed: %s\n", strerror(errno)); return 1; }

    struct bpf_insn ins[32];
    int n = 0;
    ins[n++] = I(BPF_ALU64|BPF_MOV|BPF_X, 2, 10, 0, 0);        /* r2 = fp */
    ins[n++] = I(BPF_ALU64|BPF_ADD|BPF_K, 2, 0, 0, -4);        /* r2 += -4 */
    ins[n++] = I(BPF_ST|BPF_W|BPF_MEM, 2, 0, 0, 0);            /* key = 0 */
    ins[n++] = I(BPF_LD|BPF_DW|BPF_IMM, 1, BPF_PSEUDO_MAP_FD, 0, ctr);
    ins[n++] = I(0, 0, 0, 0, 0);
    ins[n++] = I(BPF_JMP|BPF_CALL, 0, 0, 0, FN_map_lookup_elem);
    int j_null = n;
    ins[n++] = I(BPF_JMP|BPF_JEQ|BPF_K, 0, 0, 0, 0);          /* if r0 == 0 goto out */
    ins[n++] = I(BPF_LDX|BPF_DW|BPF_MEM, 3, 0, 0, 0);          /* r3 = *ctr */
    ins[n++] = I(BPF_ALU64|BPF_MOV|BPF_X, 4, 3, 0, 0);         /* r4 = r3 */
    ins[n++] = I(BPF_ALU64|BPF_ADD|BPF_K, 4, 0, 0, 1);         /* r4 += 1 */
    ins[n++] = I(BPF_STX|BPF_DW|BPF_MEM, 0, 4, 0, 0);          /* *ctr = r4 */
    ins[n++] = I(BPF_ALU64|BPF_MOV|BPF_X, 0, 3, 0, 0);         /* r0 = r3 */
    ins[n++] = I(BPF_ALU64|BPF_ADD|BPF_K, 0, 0, 0, 1700000000);/* r0 += 1700000000 */
    ins[n++] = I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0);
    int out = n;
    ins[n++] = I(BPF_ALU64|BPF_MOV|BPF_K, 0, 0, 0, 0);
    ins[n++] = I(BPF_JMP|BPF_EXIT, 0, 0, 0, 0);
    ins[j_null].off = (s16)(out - j_null - 1);

    static char log[65536];
    struct attr_prog_load2 a;
    memset(&a, 0, sizeof a);
    a.prog_type = PROG_TYPE_TRACING;
    a.insn_cnt = (u32)n;
    a.insns = (u64)(uintptr_t)ins;
    a.license = (u64)(uintptr_t)"GPL";
    a.log_level = 1;
    a.log_size = sizeof log;
    a.log_buf = (u64)(uintptr_t)log;
    a.expected_attach_type = ATYPE_MODIFY_RETURN;
    a.attach_btf_id = btf_id;
    int pfd = bpf_call(CMD_PROG_LOAD, &a, sizeof a);
    if (pfd < 0) {
        printf("fmod_ret prog load failed: %s\n%s\n", strerror(errno), log);
        return 1;
    }
    printf("fmod_ret program loaded (fd=%d)\n", pfd);

    struct attr_link_create lc;
    memset(&lc, 0, sizeof lc);
    lc.prog_fd = (u32)pfd;
    lc.target_fd = 0;
    lc.attach_type = ATYPE_MODIFY_RETURN;
    int lfd = bpf_call(CMD_LINK_CREATE, &lc, sizeof lc);
    if (lfd < 0) {
        printf("link create failed: %s\n", strerror(errno));
        return 1;
    }
    printf("fmod_ret attached (link fd=%d)\n", lfd);

    for (int i = 0; i < 3; i++) {
        struct timespec t;
        clock_gettime(CLOCK_REALTIME, &t);
        printf("after:  syscall(SYS_time)=%lld  clock_gettime=%lld.%09ld\n",
               (long long)syscall(SYS_time, 0), (long long)t.tv_sec, t.tv_nsec);
    }
    return 0;
}

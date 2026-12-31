/* scxraw.c — FTLC-only sched_ext FIFO loader: raw bpf() + hand-written BPF insns.
 *
 * No clang, no libbpf, no BPF ELF object.  Everything libbpf did for the
 * struct_ops map (lane A round 3) is done here with bpf() syscalls directly:
 *   1. walk /sys/kernel/btf/vmlinux for struct sched_ext_ops (member offsets +
 *      member indices), struct bpf_struct_ops_sched_ext_ops (map value type),
 *      task_struct.pid offset, and the kfunc BTF ids (scx_bpf_dispatch,
 *      scx_bpf_consume)
 *   2. load two BPF_PROG_TYPE_STRUCT_OPS programs assembled by hand, with
 *      attach_btf_id = sched_ext_ops BTF id and expected_attach_type = member
 *      index; kfunc calls encoded as BPF_PSEUDO_KFUNC_CALL
 *   3. create the BPF_MAP_TYPE_STRUCT_OPS map (btf_fd = a tiny user BTF object,
 *      btf_vmlinux_value_type_id = bpf_struct_ops_sched_ext_ops) and
 *      MAP_UPDATE_ELEM with name + u32 prog fds in the pointer slots
 *   4. run a command under the scheduler, dump enq_count/enq_seq, detach
 *
 * Same FIFO schedule as src/fifo.bpf.c:
 *   enqueue(p, enq_flags): record p->pid into enq_seq[*enq_count] (<4096),
 *       bump *enq_count, scx_bpf_dispatch(p, SCX_DSQ_GLOBAL, SCX_SLICE_DFL, enq_flags)
 *   dispatch(cpu, prev):  scx_bpf_consume(SCX_DSQ_GLOBAL)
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

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int16_t s16; typedef int32_t s32;

/* ---------------- raw bpf() ---------------- */
struct bpf_insn { u8 code; u8 dst_reg:4; u8 src_reg:4; s16 off; s32 imm; };
#define I(code_, dst_, src_, off_, imm_) \
    ((struct bpf_insn){.code = (code_), .dst_reg = (dst_), .src_reg = (src_), .off = (off_), .imm = (imm_)})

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
#define BPF_MOV  0xb0
#define BPF_JEQ  0x10
#define BPF_JGT  0x20
#define BPF_CALL 0x80
#define BPF_EXIT 0x90
#define BPF_PSEUDO_MAP_FD 1
#define BPF_PSEUDO_KFUNC_CALL 2

#define CMD_MAP_CREATE 0
#define CMD_MAP_LOOKUP_ELEM 1
#define CMD_MAP_UPDATE_ELEM 2
#define CMD_MAP_DELETE_ELEM 3
#define CMD_PROG_LOAD 5
#define CMD_BTF_LOAD 18

#define MAP_ARRAY 2
#define MAP_STRUCT_OPS 26
#define PROG_TYPE_STRUCT_OPS 27

#define FN_map_lookup_elem 1
#define FN_map_update_elem 2

#ifndef SYS_bpf
#define SYS_bpf 321
#endif

union bpf_attr_local {
    struct {
        u32 map_type, key_size, value_size, max_entries, map_flags;
        u32 inner_map_fd, numa_node;
        char map_name[16];
        u32 map_ifindex, btf_fd, btf_key_type_id, btf_value_type_id,
            btf_vmlinux_value_type_id;
        u64 map_extra;
        s32 value_type_btf_obj_fd;
        s32 map_token_fd;
    };
    struct {
        u32 map_fd;
        u32 _pad;
        u64 key;
        u64 value;
        u64 flags;
    } elem;
    struct {
        u32 prog_type, insn_cnt;
        u64 insns, license;
        u32 log_level, log_size;
        u64 log_buf;
        u32 kern_version, prog_flags;
        char prog_name[16];
        u32 prog_ifindex, expected_attach_type, prog_btf_fd, func_info_rec_size;
        u64 func_info;
        u32 func_info_cnt, line_info_rec_size;
        u64 line_info;
        u32 line_info_cnt, attach_btf_id, attach_btf_obj_fd;
    } prog;
    struct {
        u64 btf, btf_log_buf;
        u32 btf_size, btf_log_size, btf_log_level;
    } btf;
};

static int bpf_call(int cmd, union bpf_attr_local *a) {
    return (int)syscall(SYS_bpf, cmd, a, sizeof(*a));
}

/* ---------------- minimal BTF walker ---------------- */
struct btf_header_l { u16 magic; u8 version; u8 flags; u32 hdr_len, type_off, type_len, str_off, str_len; };
struct btf_member_l { u32 name_off; u32 type; u32 offset; };

static char *btf_buf;
static size_t btf_size;
static u32 btf_type_len, btf_str_len;
static const char *btf_types, *btf_strs;

struct st_found {
    u32 id, size, vlen, kflag;
    const u8 *ptr; /* points at the 12-byte btf_type record */
};

static int btf_load_file(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) { fprintf(stderr, "open %s: %s\n", path, strerror(errno)); return -1; }
    size_t cap = 1 << 20, total = 0;
    btf_buf = malloc(cap);
    ssize_t rr;
    while ((rr = read(fd, btf_buf + total, cap - total)) > 0) {
        total += (size_t)rr;
        if (total == cap) { cap <<= 1; btf_buf = realloc(btf_buf, cap); }
    }
    close(fd);
    struct btf_header_l h;
    memcpy(&h, btf_buf, sizeof h);
    if (h.magic != 0xeb9f) { fprintf(stderr, "bad btf magic %x\n", h.magic); return -1; }
    btf_size = total;
    btf_types = btf_buf + h.hdr_len + h.type_off;
    btf_type_len = h.type_len;
    btf_strs = btf_buf + h.hdr_len + h.str_off;
    btf_str_len = h.str_len;
    return 0;
}

static const char *btf_name(u32 off) { return off < btf_str_len ? btf_strs + off : ""; }

static u32 kind_extra(u32 kind, u32 vlen) {
    switch (kind) {
    case 1: return 4;              /* INT */
    case 3: return 12;             /* ARRAY */
    case 4: case 5: return 12 * vlen; /* STRUCT/UNION */
    case 6: return 8 * vlen;       /* ENUM */
    case 13: return 8 * vlen;      /* FUNC_PROTO */
    case 14: return 4;             /* VAR */
    case 15: return 12 * vlen;     /* DATASEC */
    case 17: return 4;             /* DECL_TAG */
    case 19: return 12 * vlen;     /* ENUM64 */
    default: return 0;
    }
}

/* iterate types; on each type call want(name, kind, id, info, size_type, extra_ptr) */
static u32 next_type_off;

static int btf_walk_find(const char *want, u32 want_kind, struct st_found *out) {
    u32 off = 0, id = 1;
    while (off + 12 <= btf_type_len) {
        const u8 *p = (const u8 *)btf_types + off;
        u32 name_off, info, size_type;
        memcpy(&name_off, p, 4);
        memcpy(&info, p + 4, 4);
        memcpy(&size_type, p + 8, 4);
        u32 kind = (info >> 24) & 0x1f;
        u32 vlen = info & 0xffff;
        if (kind == want_kind && strcmp(btf_name(name_off), want) == 0) {
            out->id = id; out->size = size_type; out->vlen = vlen;
            out->kflag = info >> 31;
            out->ptr = p;
            return 0;
        }
        off += 12 + kind_extra(kind, vlen);
        id++;
    }
    return -1;
}

/* find member by name in a STRUCT/UNION found record; returns 0 and fills
 * member index, byte offset (only valid for non-bitfield / low bytes) */
static int btf_member_find(const struct st_found *st, const char *mname,
                           u32 *idx_out, u32 *bitoff_out, u32 *type_id_out) {
    const u8 *p = st->ptr + 12;
    for (u32 i = 0; i < st->vlen; i++) {
        struct btf_member_l m;
        memcpy(&m, p + 12 * i, 12);
        if (strcmp(btf_name(m.name_off), mname) == 0) {
            u32 bitoff = st->kflag ? (m.offset & 0xffffff) : m.offset;
            if (idx_out) *idx_out = i;
            if (bitoff_out) *bitoff_out = bitoff;
            if (type_id_out) *type_id_out = m.type;
            return 0;
        }
    }
    return -1;
}

static int btf_find_func(const char *name, u32 *id_out) {
    struct st_found f;
    /* BTF_KIND_FUNC == 12 */
    if (btf_walk_find(name, 12, &f) < 0) return -1;
    *id_out = f.id;
    return 0;
}

/* ---------------- maps / progs ---------------- */
static int map_create_arr(u32 type, u32 ksz, u32 vsz, u32 max) {
    union bpf_attr_local a;
    memset(&a, 0, sizeof a);
    a.map_type = type; a.key_size = ksz; a.value_size = vsz; a.max_entries = max;
    return bpf_call(CMD_MAP_CREATE, &a);
}

static int load_user_btf(void) {
    /* tiny but valid user BTF: id 1 = INT "int" (32 bits) */
    static const u8 blob[] = {
        /* header */
        0x9f, 0xeb, 0x01, 0x00, 0x18, 0x00, 0x00, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00,
        0x10, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00,
        /* type 1: name_off=1 ("int"), info=(INT<<24), size=4 */
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
        0x04, 0x00, 0x00, 0x00,
        /* int info: 32 bits */
        0x20, 0x00, 0x00, 0x00,
        /* strings: "\0int\0" */
        0x00, 0x69, 0x6e, 0x74, 0x00,
    };
    static char log[8192];
    union bpf_attr_local a;
    memset(&a, 0, sizeof a);
    a.btf.btf = (u64)(uintptr_t)blob;
    a.btf.btf_size = sizeof blob;
    a.btf.btf_log_buf = (u64)(uintptr_t)log;
    a.btf.btf_log_size = sizeof log;
    a.btf.btf_log_level = 1;
    int fd = bpf_call(CMD_BTF_LOAD, &a);
    if (fd < 0) fprintf(stderr, "user BTF load failed: %s\n%s\n", strerror(errno), log);
    return fd;
}

static int prog_load(const struct bpf_insn *ins, int n, u32 attach_btf_id,
                     u32 member_idx, const char *name) {
    static char log[262144];
    union bpf_attr_local a;
    memset(&a, 0, sizeof a);
    memset(log, 0, sizeof log);
    a.prog.prog_type = PROG_TYPE_STRUCT_OPS;
    a.prog.insn_cnt = (u32)n;
    a.prog.insns = (u64)(uintptr_t)ins;
    a.prog.license = (u64)(uintptr_t)"GPL";
    a.prog.log_level = 1;
    a.prog.log_size = sizeof log;
    a.prog.log_buf = (u64)(uintptr_t)log;
    a.prog.expected_attach_type = member_idx;
    a.prog.attach_btf_id = attach_btf_id;
    snprintf(a.prog.prog_name, sizeof a.prog.prog_name, "%s", name);
    int fd = bpf_call(CMD_PROG_LOAD, &a);
    if (fd < 0)
        fprintf(stderr, "prog %s load failed: %s\n%s\n", name, strerror(errno), log);
    return fd;
}

/* ---------------- the two FIFO programs ---------------- */
#define SCX_DSQ_GLOBAL 0x8000000000000001ULL
#define SCX_SLICE_DFL  20000000ULL

static int build_enqueue(struct bpf_insn *ins, int enq_count_fd, int enq_seq_fd,
                         u32 pid_off, u32 kfunc_dispatch) {
    int n = 0;
    int j_null, j_gt, l_inc;
    ins[n++] = I(BPF_LDX | BPF_DW | BPF_MEM, 6, 1, 0, 0);       /* r6 = ctx[0] = p */
    ins[n++] = I(BPF_LDX | BPF_DW | BPF_MEM, 7, 1, 8, 0);       /* r7 = ctx[1] = enq_flags */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_K, 1, 0, 0, 0);
    ins[n++] = I(BPF_STX | BPF_W | BPF_MEM, 10, 1, -4, 0);      /* *(u32*)(fp-4) = 0 */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 2, 10, 0, 0);
    ins[n++] = I(BPF_ALU64 | BPF_ADD | BPF_K, 2, 0, 0, -4);     /* r2 = &zero */
    ins[n++] = I(BPF_LD | BPF_DW | BPF_IMM, 1, BPF_PSEUDO_MAP_FD, 0, enq_count_fd);
    ins[n++] = I(0, 0, 0, 0, 0);
    ins[n++] = I(BPF_JMP | BPF_CALL, 0, 0, 0, FN_map_lookup_elem);
    j_null = n;
    ins[n++] = I(BPF_JMP | BPF_JEQ | BPF_K, 0, 0, 0, 0);        /* if r0 == NULL goto dispatch */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 8, 0, 0, 0);      /* r8 = v */
    ins[n++] = I(BPF_LDX | BPF_W | BPF_MEM, 1, 0, 0, 0);        /* r1 = (u32)*v = idx */
    ins[n++] = I(BPF_STX | BPF_W | BPF_MEM, 10, 1, -8, 0);      /* key = idx */
    j_gt = n;
    ins[n++] = I(BPF_JMP | BPF_JGT | BPF_K, 1, 0, 0, 4095);     /* if idx > 4095 goto inc */
    ins[n++] = I(BPF_LDX | BPF_W | BPF_MEM, 2, 6, (s16)pid_off, 0); /* pid = p->pid */
    ins[n++] = I(BPF_STX | BPF_W | BPF_MEM, 10, 2, -12, 0);     /* val = pid */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 2, 10, 0, 0);
    ins[n++] = I(BPF_ALU64 | BPF_ADD | BPF_K, 2, 0, 0, -8);     /* &idx */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 3, 10, 0, 0);
    ins[n++] = I(BPF_ALU64 | BPF_ADD | BPF_K, 3, 0, 0, -12);    /* &pid */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_K, 4, 0, 0, 0);      /* BPF_ANY */
    ins[n++] = I(BPF_LD | BPF_DW | BPF_IMM, 1, BPF_PSEUDO_MAP_FD, 0, enq_seq_fd);
    ins[n++] = I(0, 0, 0, 0, 0);
    ins[n++] = I(BPF_JMP | BPF_CALL, 0, 0, 0, FN_map_update_elem);
    l_inc = n;
    ins[n++] = I(BPF_LDX | BPF_DW | BPF_MEM, 1, 8, 0, 0);       /* *v */
    ins[n++] = I(BPF_ALU64 | BPF_ADD | BPF_K, 1, 0, 0, 1);
    ins[n++] = I(BPF_STX | BPF_DW | BPF_MEM, 8, 1, 0, 0);       /* *v = *v + 1 */
    /* dispatch */
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 1, 6, 0, 0);      /* r1 = p */
    ins[n++] = I(BPF_LD | BPF_DW | BPF_IMM, 2, 0, 0, (s32)(u32)SCX_DSQ_GLOBAL);
    ins[n++] = I(0, 0, 0, 0, (s32)(u32)(SCX_DSQ_GLOBAL >> 32));
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_K, 3, 0, 0, (s32)SCX_SLICE_DFL);
    ins[n++] = I(BPF_ALU64 | BPF_MOV | BPF_X, 4, 7, 0, 0);      /* r4 = enq_flags */
    ins[n++] = I(BPF_JMP | BPF_CALL, 0, BPF_PSEUDO_KFUNC_CALL, 0, (s32)kfunc_dispatch);
    ins[n++] = I(BPF_JMP | BPF_EXIT, 0, 0, 0, 0);
    /* patch jumps: j_null -> dispatch (n-7: the mov r1=r6), j_gt -> l_inc */
    ins[j_null].off = (s16)((n - 7) - j_null - 1);
    ins[j_gt].off = (s16)(l_inc - j_gt - 1);
    return n;
}

static int build_dispatch(struct bpf_insn *ins, u32 kfunc_consume) {
    int n = 0;
    ins[n++] = I(BPF_LD | BPF_DW | BPF_IMM, 1, 0, 0, (s32)(u32)SCX_DSQ_GLOBAL);
    ins[n++] = I(0, 0, 0, 0, (s32)(u32)(SCX_DSQ_GLOBAL >> 32));
    ins[n++] = I(BPF_JMP | BPF_CALL, 0, BPF_PSEUDO_KFUNC_CALL, 0, (s32)kfunc_consume);
    ins[n++] = I(BPF_JMP | BPF_EXIT, 0, 0, 0, 0);
    return n;
}

static u64 map_lookup_u64(int fd, u32 key) {
    u64 v = 0;
    union bpf_attr_local a;
    memset(&a, 0, sizeof a);
    a.elem.map_fd = (u32)fd;
    a.elem.key = (u64)(uintptr_t)&key;
    a.elem.value = (u64)(uintptr_t)&v;
    if (bpf_call(CMD_MAP_LOOKUP_ELEM, &a) < 0) return 0;
    return v;
}

static u32 map_lookup_u32(int fd, u32 key) {
    u32 v = 0;
    union bpf_attr_local a;
    memset(&a, 0, sizeof a);
    a.elem.map_fd = (u32)fd;
    a.elem.key = (u64)(uintptr_t)&key;
    a.elem.value = (u64)(uintptr_t)&v;
    if (bpf_call(CMD_MAP_LOOKUP_ELEM, &a) < 0) return 0;
    return v;
}

int main(int argc, char **argv) {
    printf("=== scxraw (FTLC-only raw bpf sched_ext FIFO) ===\n");

    if (btf_load_file("/sys/kernel/btf/vmlinux") < 0) return 1;

    struct st_found sx, sxv, ts;
    if (btf_walk_find("sched_ext_ops", 4, &sx) < 0) {
        fprintf(stderr, "sched_ext_ops not in BTF\n"); return 1;
    }
    if (btf_walk_find("bpf_struct_ops_sched_ext_ops", 4, &sxv) < 0) {
        fprintf(stderr, "bpf_struct_ops_sched_ext_ops not in BTF\n"); return 1;
    }
    if (btf_walk_find("task_struct", 4, &ts) < 0) {
        fprintf(stderr, "task_struct not in BTF\n"); return 1;
    }

    u32 name_idx, name_bitoff, name_type;
    u32 enq_idx, enq_bitoff, enq_type;
    u32 disp_idx, disp_bitoff, disp_type;
    u32 data_idx, data_bitoff, data_type;
    if (btf_member_find(&sx, "name", &name_idx, &name_bitoff, &name_type) < 0 ||
        btf_member_find(&sx, "enqueue", &enq_idx, &enq_bitoff, &enq_type) < 0 ||
        btf_member_find(&sx, "dispatch", &disp_idx, &disp_bitoff, &disp_type) < 0) {
        fprintf(stderr, "sched_ext_ops member lookup failed\n"); return 1;
    }
    if (btf_member_find(&sxv, "data", &data_idx, &data_bitoff, &data_type) < 0) {
        fprintf(stderr, "bpf_struct_ops_sched_ext_ops.data not found\n"); return 1;
    }
    u32 pid_idx, pid_bitoff, pid_type;
    if (btf_member_find(&ts, "pid", &pid_idx, &pid_bitoff, &pid_type) < 0) {
        fprintf(stderr, "task_struct.pid not found\n"); return 1;
    }

    u32 kf_dispatch, kf_consume;
    if (btf_find_func("scx_bpf_dispatch", &kf_dispatch) < 0 ||
        btf_find_func("scx_bpf_consume", &kf_consume) < 0) {
        fprintf(stderr, "scx kfunc BTF ids not found\n"); return 1;
    }

    printf("btf: sched_ext_ops id=%u size=%u vlen=%u kflag=%u\n", sx.id, sx.size, sx.vlen, sx.kflag);
    printf("btf: member name idx=%u off=%u | enqueue idx=%u off=%u | dispatch idx=%u off=%u\n",
           name_idx, name_bitoff / 8, enq_idx, enq_bitoff / 8, disp_idx, disp_bitoff / 8);
    printf("btf: sched_ext_ops.data in value type: struct id=%u size=%u data_off=%u\n",
           sxv.id, sxv.size, data_bitoff / 8);
    printf("btf: task_struct.pid off=%u\n", pid_bitoff / 8);
    printf("btf: kfunc scx_bpf_dispatch=%u scx_bpf_consume=%u\n", kf_dispatch, kf_consume);

    int enq_count = map_create_arr(MAP_ARRAY, 4, 8, 1);
    int enq_seq = map_create_arr(MAP_ARRAY, 4, 4, 4096);
    if (enq_count < 0 || enq_seq < 0) {
        fprintf(stderr, "array map create failed: %s\n", strerror(errno)); return 1;
    }
    printf("maps: enq_count fd=%d enq_seq fd=%d\n", enq_count, enq_seq);

    struct bpf_insn ins[64];
    int n = build_enqueue(ins, enq_count, enq_seq, pid_bitoff / 8, kf_dispatch);
    int n_enq = n;
    int p_enq = prog_load(ins, n, sx.id, enq_idx, "detsim_enqueue");
    if (p_enq < 0) return 1;
    n = build_dispatch(ins, kf_consume);
    int p_disp = prog_load(ins, n, sx.id, disp_idx, "detsim_dispatch");
    if (p_disp < 0) return 1;
    printf("progs: enqueue fd=%d (%d insns), dispatch fd=%d (%d insns)\n", p_enq, n_enq, p_disp, n);

    int ubtf = load_user_btf();
    if (ubtf < 0) return 1;

    union bpf_attr_local ca;
    memset(&ca, 0, sizeof ca);
    ca.map_type = MAP_STRUCT_OPS;
    ca.key_size = 4;
    ca.value_size = sxv.size;
    ca.max_entries = 1;
    ca.map_flags = 0;
    ca.btf_fd = (u32)ubtf;
    ca.btf_vmlinux_value_type_id = sxv.id;
    int stmap = bpf_call(CMD_MAP_CREATE, &ca);
    if (stmap < 0) {
        fprintf(stderr, "struct_ops map create failed: %s\n", strerror(errno)); return 1;
    }
    printf("struct_ops map fd=%d value_size=%u\n", stmap, sxv.size);

    u8 *val = calloc(1, sxv.size);
    u32 data_off = data_bitoff / 8;
    snprintf((char *)(val + data_off + name_bitoff / 8), 16, "%s", "detsim_fifo");
    *(u64 *)(val + data_off + enq_bitoff / 8) = (u64)(u32)p_enq;
    *(u64 *)(val + data_off + disp_bitoff / 8) = (u64)(u32)p_disp;

    u32 key0 = 0;
    union bpf_attr_local ua;
    memset(&ua, 0, sizeof ua);
    ua.elem.map_fd = (u32)stmap;
    ua.elem.key = (u64)(uintptr_t)&key0;
    ua.elem.value = (u64)(uintptr_t)val;
    ua.elem.flags = 0;
    int err = bpf_call(CMD_MAP_UPDATE_ELEM, &ua);
    if (err < 0) {
        fprintf(stderr, "struct_ops map update/attach failed: %s\n", strerror(errno));
        return 1;
    }
    printf("SCX detsim_fifo attached (raw bpf, no libbpf)\n");
    fflush(stdout);

    if (argc > 1) {
        pid_t pid = fork();
        if (pid == 0) {
            execvp(argv[1], &argv[1]);
            _exit(127);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        printf("cmd exited %d\n", st);
    }

    u64 cnt = map_lookup_u64(enq_count, 0);
    printf("enqueue count = %llu\n", (unsigned long long)cnt);
    u64 lim = cnt < 24 ? cnt : 24;
    printf("first %llu enqueued pids:", (unsigned long long)lim);
    for (u64 i = 0; i < lim; i++)
        printf(" %u", map_lookup_u32(enq_seq, (u32)i));
    printf("\n");

    union bpf_attr_local da;
    memset(&da, 0, sizeof da);
    da.elem.map_fd = (u32)stmap;
    da.elem.key = (u64)(uintptr_t)&key0;
    err = bpf_call(CMD_MAP_DELETE_ELEM, &da);
    if (err < 0) fprintf(stderr, "detach (map delete) failed: %s\n", strerror(errno));
    else printf("SCX detsim_fifo detached\n");
    return 0;
}

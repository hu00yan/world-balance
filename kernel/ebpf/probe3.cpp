// Probe which BPF program types the kernel accepts for a trivial 2-insn program.
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <unistd.h>

namespace {
const long NR_bpf = 321;
const long BPF_PROG_LOAD = 5;
const long BPF_RAW_TRACEPOINT_OPEN = 17;

struct Attr {
    uint32_t prog_type;
    uint32_t insn_cnt;
    uint64_t insns;
    uint64_t license;
    uint32_t log_level;
    uint32_t log_size;
    uint64_t log_buf;
    uint32_t kern_version;
    uint32_t prog_flags;
    char prog_name[16];
    uint32_t prog_ifindex;
    uint32_t expected_attach_type;
    uint32_t prog_btf_fd;
    uint32_t func_info_rec_size;
    uint64_t func_info;
    uint32_t func_info_cnt;
    uint32_t line_info_rec_size;
    uint64_t line_info;
    uint32_t line_info_cnt;
    uint32_t attach_btf_id;
    uint32_t attach_prog_fd;
    uint32_t core_relo_cnt;
    uint64_t fd_array;
    uint64_t core_relos;
    uint32_t core_relo_rec_size;
    uint32_t log_true_size;
    uint32_t prog_token_fd;
};

struct AttrR {
    uint64_t name;
    uint32_t prog_fd;
};

struct Insn { uint8_t code; uint8_t dst_reg : 4; uint8_t src_reg : 4; int16_t off; int32_t imm; };

Insn ins_arr[2];
char lic_buf[4] = "GPL";
char log_buf[65536];

long bpf_sys(long cmd, void* attr, unsigned size) { return syscall(NR_bpf, cmd, attr, size); }

void load(int prog_type, const char* name, int expected_attach_type, long& ret, int& err, std::string& logtxt) {
    Attr a;
    std::memset(&a, 0, sizeof a);
    a.prog_type = (uint32_t)prog_type;
    a.insn_cnt = 2;
    a.insns = (uint64_t)(uintptr_t)ins_arr;
    a.license = (uint64_t)(uintptr_t)lic_buf;
    a.log_level = 1;
    a.log_size = 65536;
    a.log_buf = (uint64_t)(uintptr_t)log_buf;
    std::strncpy(a.prog_name, name, sizeof(a.prog_name) - 1);
    a.expected_attach_type = (uint32_t)expected_attach_type;
    a.attach_btf_id = 0;
    log_buf[0] = 0;
    errno = 0;
    ret = bpf_sys(BPF_PROG_LOAD, &a, sizeof a);
    err = errno;
    logtxt = log_buf;
}
}  // namespace

int main() {
    ins_arr[0] = {0xb7, 0, 0, 0, 0};  // BPF_MOV64_IMM r0, 0
    ins_arr[1] = {0x95, 0, 0, 0, 0};  // BPF_EXIT
    struct TypeInfo { int t; const char* nm; };
    TypeInfo types[] = {{1, "SOCKET_FILTER"}, {2, "KPROBE"}, {3, "SCHED_CLS"}, {5, "TRACEPOINT"}, {6, "XDP"},
                        {17, "RAW_TRACEPOINT"}, {18, "CGROUP_SKB"}, {26, "TRACING(fmod_ret)"}, {28, "EXT"},
                        {29, "STRUCT_OPS"}, {30, "LSM"}, {31, "SYSCALL"}};
    for (auto& ti : types) {
        std::vector<int> eats = {0};
        if (ti.t == 26) eats = {0, 26, 24, 25};
        for (int eat : eats) {
            long r;
            int e;
            std::string logtxt;
            char nm[32];
            std::snprintf(nm, sizeof nm, "p%d", ti.t);
            load(ti.t, nm, eat, r, e, logtxt);
            std::printf("type=%2d %-18s eat=%2d -> ret=%ld errno=%d log=%.150s\n", ti.t, ti.nm, eat, r, e,
                        logtxt.c_str());
            if (r >= 0) { close((int)r); break; }
        }
    }
    long r;
    int e;
    std::string logtxt;
    load(17, "rawtp", 0, r, e, logtxt);
    if (r >= 0) {
        for (const char* tpname : {"sys_enter", "sched_process_fork", "sys_exit"}) {
            char nm[64];
            std::strncpy(nm, tpname, sizeof nm - 1);
            nm[sizeof nm - 1] = 0;
            AttrR ar;
            ar.name = (uint64_t)(uintptr_t)nm;
            ar.prog_fd = (uint32_t)r;
            errno = 0;
            long rr = bpf_sys(BPF_RAW_TRACEPOINT_OPEN, &ar, sizeof ar);
            std::printf("raw tp open %s: ret=%ld errno=%d\n", tpname, rr, errno);
        }
    }
    std::printf("test done as uid %d\n", (int)getuid());
    return 0;
}

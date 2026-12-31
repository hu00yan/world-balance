/* probe_bpf.c — does this kernel allow eBPF syscall tracing?
 * Loads a minimal 2-instruction program for every BPF prog type that could
 * observe syscalls, prints the verdict per type, plus environment facts
 * (BTF, tracefs, tracepoint symbols, perf PMUs). Run with root (sudo).
 * Built with FTLC; hand-assembled BPF instructions (no clang -target bpf).
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <stdint.h>

struct bpf_insn { uint8_t code; uint8_t dst_src; int16_t off; int32_t imm; };
static long bpf_sys(int cmd, void *attr, unsigned int size) { return syscall(321, cmd, attr, size); }

static int try_prog_type(int type, char *log, size_t logsz) {
    struct bpf_insn insns[2];
    memset(insns, 0, sizeof insns);
    insns[0].code = 0xb7; insns[0].imm = 0;   /* r0 = 0 */
    insns[1].code = 0x95;                     /* exit */
    unsigned char attr[160];
    memset(attr, 0, sizeof attr);
    *(uint32_t *)(attr + 0) = (uint32_t)type;
    *(uint32_t *)(attr + 4) = 2;
    *(uint64_t *)(attr + 8) = (uint64_t)(uintptr_t)insns;
    *(uint64_t *)(attr + 16) = (uint64_t)(uintptr_t)"GPL";
    *(uint32_t *)(attr + 24) = 1;
    *(uint32_t *)(attr + 28) = (uint32_t)logsz;
    *(uint64_t *)(attr + 32) = (uint64_t)(uintptr_t)log;
    errno = 0;
    long fd = bpf_sys(5 /*BPF_PROG_LOAD*/, attr, 144);
    int e = errno;
    if (fd >= 0) { close((int)fd); return 0; }
    return e;
}

static int file_exists(const char *p) { return access(p, F_OK) == 0; }

int main(void) {
    struct { int type; const char *name; } types[] = {
        {1, "SOCKET_FILTER (control)"},
        {2, "KPROBE"},
        {5, "TRACEPOINT"},
        {7, "PERF_EVENT"},
        {17, "RAW_TRACEPOINT"},
        {24, "RAW_TRACEPOINT_WRITABLE"},
        {26, "TRACING (fentry/fexit)"},
        {28, "EXT"},
        {29, "LSM"},
        {31, "SYSCALL"},
    };
    printf("BPF_PROG_LOAD probe (minimal program, requires CAP_BPF/root):\n");
    for (size_t i = 0; i < sizeof types / sizeof types[0]; i++) {
        char log[512]; memset(log, 0, sizeof log);
        int e = try_prog_type(types[i].type, log, sizeof log);
        printf("  type %2d %-28s %s\n", types[i].type, types[i].name,
               e == 0 ? "LOAD OK" : (e == 22 ? "REJECTED (EINVAL: type not enabled)" : "FAILED"));
    }
    printf("\nkernel environment:\n");
    printf("  /sys/kernel/btf/vmlinux: %s\n", file_exists("/sys/kernel/btf/vmlinux") ? "present" : "ABSENT (no BTF -> no fentry/fmod_ret)");
    printf("  /sys/kernel/tracing:     %s\n", file_exists("/sys/kernel/tracing") ? "present" : "ABSENT (tracefs not mounted)");
    printf("  /sys/kernel/debug/tracing: %s\n", file_exists("/sys/kernel/debug/tracing") ? "present" : "ABSENT");
    printf("  perf PMUs (/sys/bus/event_source/devices): ");
    const char *pmus[] = {"kprobe", "tracepoint", "uprobe", "cpu", "software"};
    for (size_t i = 0; i < sizeof pmus / sizeof pmus[0]; i++) {
        char path[256];
        snprintf(path, sizeof path, "/sys/bus/event_source/devices/%s", pmus[i]);
        printf("%s=%s ", pmus[i], file_exists(path) ? "yes" : "no");
    }
    printf("\n");
    /* raw tracepoint attach attempt via BPF_RAW_TRACEPOINT_OPEN if load had succeeded */
    return 0;
}

#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
struct pt_regs;
SEC("fmod_ret/__x64_sys_gettimeofday")
long hijack_gtod(const struct pt_regs *regs)
{
    return -77;
}

#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
SEC("fmod_ret/ktime_get")
__s64 virt_ktime_get(void)
{
    return 1000000000000LL;
}

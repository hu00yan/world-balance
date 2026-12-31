#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
SEC("fmod_ret/ktime_get_real_seconds")
__u64 virt_real_sec(void)
{
    return 1600000000ULL;
}

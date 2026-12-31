#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
SEC("fmod_ret/ktime_get_mono_fast_ns")
__u64 virt_kmono(void)
{
    return 1000000000000ULL;
}

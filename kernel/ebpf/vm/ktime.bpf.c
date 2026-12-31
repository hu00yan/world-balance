#include <linux/bpf.h>
#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, 4);
    __type(key, __u32);
    __type(value, __u64);
} clk SEC(".maps");
SEC("fmod_ret/ktime_get_ns")
__u64 virt_ktime_ns(void)
{
    __u32 k = 0;
    __u64 *v = bpf_map_lookup_elem(&clk, &k);
    if (!v) return 0;
    __u64 cur = *v;
    *v = cur + 100000ULL;
    return 1000000000000ULL + cur;
}

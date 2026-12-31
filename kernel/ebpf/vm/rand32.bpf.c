#include <linux/bpf.h>
#include <linux/types.h>
#include <bpf/bpf_helpers.h>
char LICENSE[] SEC("license") = "GPL";
struct {
    __uint(type, BPF_MAP_TYPE_ARRAY);
    __uint(max_entries, 4);
    __type(key, __u32);
    __type(value, __u64);
} rng32 SEC(".maps");
SEC("fmod_ret/get_random_u32")
__u32 det_rand_u32(void)
{
    __u32 k = 0;
    __u64 *v = bpf_map_lookup_elem(&rng32, &k);
    if (!v) return 0;
    __u64 x = *v;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    if (!x) x = 0x9e3779b97f4a7c15ULL;
    *v = x;
    return (__u32)x;
}

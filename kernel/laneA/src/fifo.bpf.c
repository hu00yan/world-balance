#include <scx/common.bpf.h>

char _license[] SEC("license") = "GPL";

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 1);
	__type(key, u32);
	__type(value, u64);
} enq_count SEC(".maps");

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 4096);
	__type(key, u32);
	__type(value, u32);
} enq_seq SEC(".maps");

static u64 *enq_cnt;

void BPF_STRUCT_OPS(detsim_enqueue, struct task_struct *p, u64 enq_flags)
{
	u32 idx, zero = 0;
	u64 *v = bpf_map_lookup_elem(&enq_count, &zero);
	if (v) {
		idx = (u32)*v;
		if (idx < 4096) {
			u32 pid = p->pid;
			bpf_map_update_elem(&enq_seq, &idx, &pid, BPF_ANY);
		}
		*v = *v + 1;
	}
	scx_bpf_dispatch(p, SCX_DSQ_GLOBAL, SCX_SLICE_DFL, enq_flags);
}

void BPF_STRUCT_OPS(detsim_dispatch, s32 cpu, struct task_struct *prev)
{
	scx_bpf_consume(SCX_DSQ_GLOBAL);
}

SEC(".struct_ops.link")
struct sched_ext_ops detsim_fifo_ops = {
	.name		= "detsim_fifo",
	.enqueue	= (void *)detsim_enqueue,
	.dispatch	= (void *)detsim_dispatch,
};

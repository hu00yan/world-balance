/* detsim A2: deterministic sched_ext scheduler.
 *
 * Every task is forced onto CPU 0 (select_cpu returns 0; only CPU 0 consumes
 * our custom DSQ), so a multi-vCPU VM still executes tasks strictly serially.
 * One custom FIFO DSQ (id 2), slice = INF so there is no timer preemption:
 * the only switch points are voluntary (sched_yield / block).
 *
 * cfg[0] = mode: 0 = plain FIFO for all tasks.
 * cfg[1] = seed: mode 1 makes worker threads (comm "w<digit>") use a
 *          seed-selected insertion policy: odd seed -> LIFO (SCX_ENQ_HEAD),
 *          even seed -> FIFO (tail).  Seed picks the deterministic order.
 */
#include <scx/common.bpf.h>

char _license[] SEC("license") = "GPL";

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 4);
	__type(key, u32);
	__type(value, u64);
} cfg SEC(".maps");

#define DSQ_FIFO   2

s32 BPF_STRUCT_OPS_SLEEPABLE(ds_init)
{
	u64 i;

	scx_bpf_create_dsq(DSQ_FIFO, -1);
	return 0;
}

s32 BPF_STRUCT_OPS(ds_select_cpu, struct task_struct *p, s32 prev_cpu, u64 wake_flags)
{
	return 0;
}

void BPF_STRUCT_OPS(ds_enqueue, struct task_struct *p, u64 enq_flags)
{
	u32 z = 0, s = 1;
	u64 *mode = bpf_map_lookup_elem(&cfg, &z);
	u64 *seed = bpf_map_lookup_elem(&cfg, &s);
	char c0 = p->comm[0];
	char c1 = p->comm[1];

	if (mode && *mode == 1 && seed && c0 == 'w' && c1 >= '0' && c1 <= '9') {
		/* seed 1: LIFO (head insert); other seeds: FIFO (tail) */
		if (*seed & 1)
			enq_flags |= SCX_ENQ_HEAD;
		else
			enq_flags &= ~SCX_ENQ_HEAD;
	}
	scx_bpf_dispatch(p, DSQ_FIFO, SCX_SLICE_INF, enq_flags);
	scx_bpf_kick_cpu(0, SCX_KICK_IDLE);
}

void BPF_STRUCT_OPS(ds_dispatch, s32 cpu, struct task_struct *prev)
{
	if (cpu != 0)
		return;
	scx_bpf_consume(DSQ_FIFO);
}

SEC(".struct_ops.link")
struct sched_ext_ops detsched_ops = {
	.name		= "detsched",
	.init		= (void *)ds_init,
	.select_cpu	= (void *)ds_select_cpu,
	.enqueue	= (void *)ds_enqueue,
	.dispatch	= (void *)ds_dispatch,
};

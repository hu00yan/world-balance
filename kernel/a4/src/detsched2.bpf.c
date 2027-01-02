/* detsim MT: deterministic sched_ext scheduler for general concurrent workloads.
 *
 * Every task is forced onto CPU 0 (select_cpu -> 0; only CPU 0 consumes our
 * DSQs), slice = SCX_SLICE_INF (no timer preemption), so switch points are
 * purely voluntary (block on futex/condvar, sched_yield).
 *
 * cfg[0] = mode:
 *   0 - plain FIFO single DSQ (tail enqueue).
 *   1 - seed parity: odd seed inserts at DSQ head (LIFO), even at tail (FIFO).
 *   2 - seeded bucket round-robin: each task is assigned to bucket
 *       hash(seed, comm) & 3 (4 FIFO DSQs); dispatch serves buckets in a
 *       rotating order (cursor in cfg[2]).  Seed changes the bucket
 *       partition -> different interleaving; same seed -> identical.
 * cfg[1] = seed.
 */
#include <scx/common.bpf.h>

#ifdef DETSIM_SCX_618
#define DETSIM_INSERT(p, dsq, slice, ef) scx_bpf_dsq_insert((p), (dsq), (slice), (ef))
#define DETSIM_CONSUME(dsq) scx_bpf_dsq_move_to_local(dsq)
/* In 6.18's scx/common.bpf.h SCX_DSQ_LOCAL is a weak zero-initialised
 * variable that the loader is expected to fill in; scxrun.py does not, so
 * passing it sent dsq_id 0 and made sched_ext fail with "non-existent DSQ
 * 0x0". Use the builtin local DSQ id directly. */
#define DETSIM_DSQ_LOCAL 9223372036854775810ULL
#else
#define DETSIM_INSERT(p, dsq, slice, ef) scx_bpf_dispatch((p), (dsq), (slice), (ef))
#define DETSIM_CONSUME(dsq) scx_bpf_consume(dsq)
#define DETSIM_DSQ_LOCAL SCX_DSQ_LOCAL
#endif

char _license[] SEC("license") = "GPL";

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 4);
	__type(key, u32);
	__type(value, u64);
} cfg SEC(".maps");

#define DSQ_FIFO   2
#define DSQ_VTIME  3

s32 BPF_STRUCT_OPS_SLEEPABLE(ds_init)
{
	scx_bpf_create_dsq(DSQ_FIFO, -1);
	scx_bpf_create_dsq(20, -1);
	scx_bpf_create_dsq(21, -1);
	scx_bpf_create_dsq(22, -1);
	scx_bpf_create_dsq(23, -1);
	return 0;
}

static bool is_target(struct task_struct *p)
{
	char c0 = p->comm[0], c1 = p->comm[1];

	if (c0 == 'w' && c1 == 'o')	/* workload_mt (main thread) */
		return true;
	if (c0 == 'p' && c1 == 'r')	/* prod */
		return true;
	if (c0 == 'c' && c1 == 'o')	/* cons1, cons2 */
		return true;
	if (c0 == 's' && c1 == 'l')	/* slp */
		return true;
	if ((c0 == 'm' || c0 == 'f' || c0 == 'r') && c1 >= '0' && c1 <= '9')
		return true;
	return false;
}

s32 BPF_STRUCT_OPS(ds_select_cpu, struct task_struct *p, s32 prev_cpu, u64 wake_flags)
{
	if (is_target(p))
		return 0;
	return prev_cpu;
}

static u64 task_prio(struct task_struct *p, u64 seed)
{
	u64 h = 1469598103934665603ULL ^ seed;
	int i;

#pragma unroll
	for (i = 0; i < 16; i++) {
		h ^= (u8)p->comm[i];
		h *= 1099511628211ULL;
	}
	h ^= h >> 33;
	h *= 0xff51afd7ed558ccdULL;
	h ^= h >> 33;
	return h;
}

void BPF_STRUCT_OPS(ds_enqueue, struct task_struct *p, u64 enq_flags)
{
	u32 z = 0, s = 1;
	u64 *mode = bpf_map_lookup_elem(&cfg, &z);
	u64 *seed = bpf_map_lookup_elem(&cfg, &s);

	if (!is_target(p)) {
		DETSIM_INSERT(p, DETSIM_DSQ_LOCAL, SCX_SLICE_DFL, enq_flags);
		return;
	}
	if (mode && *mode == 2 && seed) {
		u64 b = task_prio(p, *seed) & 3;
		DETSIM_INSERT(p, 20 + b, SCX_SLICE_INF, enq_flags);
	} else {
		if (mode && *mode == 1 && seed && (*seed & 1))
			enq_flags |= SCX_ENQ_HEAD;
		DETSIM_INSERT(p, DSQ_FIFO, SCX_SLICE_INF, enq_flags);
	}
#ifdef DETSIM_SCX_618
	if (enq_flags == 0)
		p->scx.slice = 0;
#else
	scx_bpf_kick_cpu(0, SCX_KICK_IDLE);
#endif
}

void BPF_STRUCT_OPS(ds_dispatch, s32 cpu, struct task_struct *prev)
{
	u32 z = 0, cz = 2;
	u64 *mode, *curp;
	u64 cur;

	if (cpu != 0)
		return;
	mode = bpf_map_lookup_elem(&cfg, &z);
	if (mode && *mode == 2) {
		curp = bpf_map_lookup_elem(&cfg, &cz);
		cur = curp ? *curp : 0;
#pragma unroll
		for (int i = 0; i < 4; i++) {
			u32 b = (u32)((cur + i) & 3);
			if (DETSIM_CONSUME(20 + b)) {
				if (curp)
					*curp = (b + 1) & 3;
				return;
			}
		}
		return;
	}
	DETSIM_CONSUME(DSQ_FIFO);
}

SEC(".struct_ops.link")
struct sched_ext_ops detsched_ops = {
	.name		= "detschedmt",
	.init		= (void *)ds_init,
	.select_cpu	= (void *)ds_select_cpu,
	.enqueue	= (void *)ds_enqueue,
	.dispatch	= (void *)ds_dispatch,
};

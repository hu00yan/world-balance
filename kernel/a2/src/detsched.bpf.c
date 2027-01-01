/* detsim A2: deterministic sched_ext scheduler.
 *
 * All tasks are forced onto CPU 0 (select_cpu returns 0, only CPU 0 consumes
 * from our DSQs), so a multi-vCPU VM still executes user tasks strictly
 * serially.  Two modes (cfg[0]):
 *   0 = FIFO: single FIFO DSQ (id 2)
 *   1 = SEED: static priority by hash(seed, pid) % NR_RANK, lowest rank first
 */
#include <scx/common.bpf.h>

/* 6.12 uses scx_bpf_dispatch/scx_bpf_consume; 6.18 renamed them and changed
 * yield re-enqueue semantics (build with -DDETSIM_SCX_618 against 6.18). */
#ifdef DETSIM_SCX_618
#define DETSIM_INSERT(p, dsq, slice, ef) scx_bpf_dsq_insert((p), (dsq), (slice), (ef))
#define DETSIM_CONSUME(dsq) scx_bpf_dsq_move_to_local(dsq)
#else
#define DETSIM_INSERT(p, dsq, slice, ef) scx_bpf_dispatch((p), (dsq), (slice), (ef))
#define DETSIM_CONSUME(dsq) scx_bpf_consume(dsq)
#endif

char _license[] SEC("license") = "GPL";

struct {
	__uint(type, BPF_MAP_TYPE_ARRAY);
	__uint(max_entries, 4);
	__type(key, u32);
	__type(value, u64);
} cfg SEC(".maps");

#define DSQ_FIFO   2
#define RANK_BASE  16
#define NR_RANK    8

static u64 rank_of(u64 id, u64 seed)
{
	u64 x = (seed * 0x9e3779b97f4a7c15ULL) ^ ((id + 1) * 0xbf58476d1ce4e5b9ULL);
	x ^= x >> 27;
	x *= 0x94d049bb133111ebULL;
	x ^= x >> 31;
	return x % NR_RANK;
}

s32 BPF_STRUCT_OPS_SLEEPABLE(ds_init)
{
	u64 i;

	scx_bpf_create_dsq(DSQ_FIFO, -1);
	for (i = 0; i < NR_RANK; i++)
		scx_bpf_create_dsq(RANK_BASE + i, -1);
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
	u64 dsq = DSQ_FIFO;
	char c0 = p->comm[0];
	char c1 = p->comm[1];

	if (mode && *mode == 1 && seed && c0 == 'w' && c1 >= '0' && c1 <= '9')
		dsq = RANK_BASE + rank_of((u64)(c1 - '0'), *seed);

	DETSIM_INSERT(p, dsq, SCX_SLICE_INF, enq_flags);
#ifdef DETSIM_SCX_618
	if (enq_flags == 0)
		p->scx.slice = 0;
#else
	scx_bpf_kick_cpu(0, SCX_KICK_IDLE);
#endif
}

void BPF_STRUCT_OPS(ds_dispatch, s32 cpu, struct task_struct *prev)
{
	u32 z = 0;
	u64 *mode;
	u64 r;

	if (cpu != 0)
		return;
	mode = bpf_map_lookup_elem(&cfg, &z);
	if (!mode)
		return;
	DETSIM_CONSUME(DSQ_FIFO);
	if (*mode == 1) {
		u32 c = 2, s = 1;
		u64 *rrp = bpf_map_lookup_elem(&cfg, &c);
		u64 *seed = bpf_map_lookup_elem(&cfg, &s);

		if (rrp && seed) {
			u64 start = (*rrp + *seed) % NR_RANK;

			for (r = 0; r < NR_RANK; r++) {
				u64 rk = (start + r) % NR_RANK;

				if (DETSIM_CONSUME(RANK_BASE + rk)) {
					*rrp = rk + 1;
					break;
				}
			}
		}
	}
}

SEC(".struct_ops.link")
struct sched_ext_ops detsched_ops = {
	.name		= "detsched",
	.init		= (void *)ds_init,
	.select_cpu	= (void *)ds_select_cpu,
	.enqueue	= (void *)ds_enqueue,
	.dispatch	= (void *)ds_dispatch,
};

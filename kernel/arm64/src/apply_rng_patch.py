#!/usr/bin/env python3
"""Detsim A3: kernel-side deterministic virtual RNG patch for linux-6.12.99.

Adds a seed-derived per-task random stream in drivers/char/random.c and routes
getrandom/get_random_bytes/get_random_u{8,16,32,64} through it when the task is
in the deterministic scope. Scope is either global (`detsim_rng.scope=global`,
default when a seed is given) or opt-in via /proc/<pid>/detsim_rng (write 1);
children inherit the scope and a derived stream key.
"""
import sys

root = sys.argv[1] if len(sys.argv) > 1 else "/home/boxd/detsimA/linux-6.12.99/"
if not root.endswith("/"): root += "/"

def patch(rel, old, new, count=1, must=True):
    p = root + rel
    s = open(p).read()
    if new in s:
        print("already patched:", rel)
        return
    if old not in s:
        if must:
            raise SystemExit("PATTERN NOT FOUND in " + rel + ":\n" + old[:200])
        print("anchor not found, skipped:", rel)
        return
    s = s.replace(old, new, count)
    open(p, "w").write(s)
    print("patched:", rel)

# ---- 1. task_struct fields ----
patch("include/linux/sched.h",
"""	/*
	 * New fields for task_struct should be added above here, so that
	 * they are included in the randomized portion of task_struct.
	 */
	randomized_struct_fields_end""",
"""	/* detsim A3: per-task deterministic RNG stream state */
	u64				detsim_rng_key;
	u64				detsim_rng_ctr;
	u32				detsim_rng_fork_seq;
	u8				detsim_rng_active;

	/*
	 * New fields for task_struct should be added above here, so that
	 * they are included in the randomized portion of task_struct.
	 */
	randomized_struct_fields_end""")

# ---- 2. declarations in include/linux/random.h ----
patch("include/linux/random.h",
"""void get_random_bytes(void *buf, size_t len);""",
"""void get_random_bytes(void *buf, size_t len);

struct task_struct;
void detsim_rng_fork(struct task_struct *parent, struct task_struct *child);
int detsim_rng_enable_task(struct task_struct *t, bool enable);""")

# ---- 3. core implementation in drivers/char/random.c ----
patch("drivers/char/random.c",
"""#include <linux/sched/isolation.h>""",
"""#include <linux/sched/isolation.h>
#include <linux/sched/task.h>
#include <linux/kstrtox.h>""")

core = r'''
/* ===== detsim A3: deterministic virtual RNG (seed-derived per-task stream) ===== */
static u64 detsim_rng_seed;
static bool detsim_rng_global = true;

static inline u64 detsim_mix64(u64 z)
{
	z += 0x9E3779B97F4A7C15ULL;
	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
	return z ^ (z >> 31);
}

static inline bool detsim_rng_on(void)
{
	return current->detsim_rng_active;
}

static u64 detsim_rng_next64(void)
{
	struct task_struct *t = current;
	u64 c = ++t->detsim_rng_ctr;

	return detsim_mix64(t->detsim_rng_key ^ (c * 0xD6E8FEB86659FD93ULL));
}

static void detsim_rng_fill(void *buf, size_t len)
{
	u8 *p = buf;

	while (len) {
		u64 v = detsim_rng_next64();
		size_t n = min_t(size_t, len, 8);
		size_t i;

		for (i = 0; i < n; i++)
			p[i] = (u8)(v >> (8 * i));
		p += n;
		len -= n;
	}
}

void detsim_rng_fork(struct task_struct *parent, struct task_struct *child)
{
	if (!parent->detsim_rng_key)
		return;
	parent->detsim_rng_fork_seq++;
	child->detsim_rng_key = detsim_mix64(parent->detsim_rng_key ^
		((u64)parent->detsim_rng_fork_seq * 0xA24BAED4963EE407ULL));
	child->detsim_rng_ctr = 0;
	child->detsim_rng_fork_seq = 0;
	child->detsim_rng_active = parent->detsim_rng_active;
}
EXPORT_SYMBOL_GPL(detsim_rng_fork);

int detsim_rng_enable_task(struct task_struct *t, bool enable)
{
	if (enable) {
		if (!detsim_rng_seed)
			return -ENODEV;
		if (!t->detsim_rng_key)
			t->detsim_rng_key = detsim_mix64(detsim_rng_seed ^
				((u64)t->pid << 32) ^ (u64)t->tgid);
		t->detsim_rng_active = 1;
	} else {
		t->detsim_rng_active = 0;
	}
	return 0;
}
EXPORT_SYMBOL_GPL(detsim_rng_enable_task);

static int __init detsim_rng_seed_setup(char *str)
{
	u64 v;

	if (!kstrtoull(str, 0, &v)) {
		detsim_rng_seed = v;
		init_task.detsim_rng_key = detsim_mix64(v);
		init_task.detsim_rng_ctr = 0;
		init_task.detsim_rng_fork_seq = 0;
		init_task.detsim_rng_active = detsim_rng_global;
		pr_info("detsim_rng: seed=0x%llx scope=%s\n", (u64)v,
			detsim_rng_global ? "global" : "optin");
	}
	return 0;
}
early_param("detsim_rng.seed", detsim_rng_seed_setup);

static int __init detsim_rng_scope_setup(char *str)
{
	if (!strcmp(str, "optin")) {
		detsim_rng_global = false;
		init_task.detsim_rng_active = 0;
	} else if (!strcmp(str, "global")) {
		detsim_rng_global = true;
		if (detsim_rng_seed)
			init_task.detsim_rng_active = 1;
	}
	return 0;
}
early_param("detsim_rng.scope", detsim_rng_scope_setup);
/* ===== end detsim A3 ===== */

'''
patch("drivers/char/random.c",
"""static void _get_random_bytes(void *buf, size_t len)
{""",
core + """static void _get_random_bytes(void *buf, size_t len)
{
	if (detsim_rng_on()) {
		detsim_rng_fill(buf, len);
		return;
	}""")

# deterministic user-copy helper + route get_random_bytes_user through it
patch("drivers/char/random.c",
"""static ssize_t get_random_bytes_user(struct iov_iter *iter)
{
	u32 chacha_state[CHACHA_STATE_WORDS];
	u8 block[CHACHA_BLOCK_SIZE];
	size_t ret = 0, copied;

	if (unlikely(!iov_iter_count(iter)))
		return 0;
""",
"""static ssize_t detsim_rng_user_copy(struct iov_iter *iter)
{
	u8 block[CHACHA_BLOCK_SIZE];
	size_t len = iov_iter_count(iter), ret = 0, copied;

	while (len) {
		size_t n = min_t(size_t, len, sizeof(block));

		detsim_rng_fill(block, n);
		copied = copy_to_iter(block, n, iter);
		ret += copied;
		if (copied != n)
			break;
		len -= n;
		if (signal_pending(current)) {
			if (!ret)
				break;
			break;
		}
		cond_resched();
	}
	memzero_explicit(block, sizeof(block));
	return ret ? ret : -EFAULT;
}

static ssize_t get_random_bytes_user(struct iov_iter *iter)
{
	u32 chacha_state[CHACHA_STATE_WORDS];
	u8 block[CHACHA_BLOCK_SIZE];
	size_t ret = 0, copied;

	if (unlikely(!iov_iter_count(iter)))
		return 0;

	if (detsim_rng_on())
		return detsim_rng_user_copy(iter);
""")

# batched get_random_u8/16/32/64 fast path
old_macro = """type get_random_ ##type(void)							<BS>
{										<BS>
	type ret;								<BS>
	unsigned long flags;							<BS>"""
new_macro = """type get_random_ ##type(void)							<BS>
{										<BS>
	type ret;								<BS>
	unsigned long flags;							<BS>
										<BS>
	if (detsim_rng_on()) {							<BS>
		detsim_rng_fill(&ret, sizeof(ret));				<BS>
		return ret;							<BS>
	}									<BS>"""
patch("drivers/char/random.c", old_macro.replace("<BS>", chr(92)), new_macro.replace("<BS>", chr(92)))

# ---- 4. fork: derive child stream from parent ----
patch("kernel/fork.c",
"""	p = dup_task_struct(current, node);
	if (!p)
		goto fork_out;
	p->flags &= ~PF_KTHREAD;""",
"""	p = dup_task_struct(current, node);
	if (!p)
		goto fork_out;
	detsim_rng_fork(current, p);
	p->flags &= ~PF_KTHREAD;""")

# ---- 5. /proc/<pid>/detsim_rng scope control ----
patch("fs/proc/base.c",
"""static const struct file_operations proc_pid_set_comm_operations = {""",
"""static int detsim_rng_proc_show(struct seq_file *m, void *v)
{
	struct inode *inode = m->private;
	struct task_struct *p = get_proc_task(inode);

	if (!p)
		return -ESRCH;
	seq_printf(m, "%d\\n", p->detsim_rng_active ? 1 : 0);
	put_task_struct(p);
	return 0;
}

static ssize_t detsim_rng_proc_write(struct file *file, const char __user *buf,
				     size_t count, loff_t *offset)
{
	struct inode *inode = file_inode(file);
	struct task_struct *p;
	char kbuf[16];
	int val, ret;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;
	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;
	kbuf[count] = 0;
	ret = kstrtoint(kbuf, 0, &val);
	if (ret)
		return ret;
	p = get_proc_task(inode);
	if (!p)
		return -ESRCH;
	if (!same_thread_group(current, p)) {
		put_task_struct(p);
		return -EINVAL;
	}
	ret = detsim_rng_enable_task(p, val != 0);
	put_task_struct(p);
	return ret ? ret : count;
}

static int detsim_rng_proc_open(struct inode *inode, struct file *filp)
{
	return single_open(filp, detsim_rng_proc_show, inode);
}

static const struct file_operations proc_pid_detsim_rng_operations = {
	.open		= detsim_rng_proc_open,
	.read		= seq_read,
	.write		= detsim_rng_proc_write,
	.llseek		= seq_lseek,
	.release	= single_release,
};

static const struct file_operations proc_pid_set_comm_operations = {""")

patch("fs/proc/base.c",
"""	REG("comm",      S_IRUGO|S_IWUSR, proc_pid_set_comm_operations),""",
"""	REG("comm",      S_IRUGO|S_IWUSR, proc_pid_set_comm_operations),
	REG("detsim_rng", S_IRUGO|S_IWUSR, proc_pid_detsim_rng_operations),""")

print("DONE")

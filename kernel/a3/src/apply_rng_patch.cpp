// apply_rng_patch.cpp — C++ port of kernel/a3/src/apply_rng_patch.py (kernel patch applier).
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

static std::string read_all(const std::string& p) { std::ifstream f(p, std::ios::binary); return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>()); }
static void write_all(const std::string& p, const std::string& s) { std::ofstream f(p, std::ios::binary); f << s; }

struct Patch { const char* rel; const char* old_s; const char* new_s; int count; bool must; };

int main(int argc, char** argv) {
    std::string root = argc > 1 ? argv[1] : "/tmp/kernel-root/";
    if (root.empty() || root.back() != '/') root += "/";
    std::vector<Patch> patches = {
        {"include/linux/sched.h", "	/*\n	 * New fields for task_struct should be added above here, so that\n	 * they are included in the randomized portion of task_struct.\n	 */\n	randomized_struct_fields_end", "	/* detsim A3: per-task deterministic RNG stream state */\n	u64				detsim_rng_key;\n	u64				detsim_rng_ctr;\n	u32				detsim_rng_fork_seq;\n	u8				detsim_rng_active;\n\n	/*\n	 * New fields for task_struct should be added above here, so that\n	 * they are included in the randomized portion of task_struct.\n	 */\n	randomized_struct_fields_end", 1, true},
        {"include/linux/random.h", "void get_random_bytes(void *buf, size_t len);", "void get_random_bytes(void *buf, size_t len);\n\nstruct task_struct;\nvoid detsim_rng_fork(struct task_struct *parent, struct task_struct *child);\nint detsim_rng_enable_task(struct task_struct *t, bool enable);", 1, true},
        {"drivers/char/random.c", "#include <linux/sched/isolation.h>", "#include <linux/sched/isolation.h>\n#include <linux/sched/task.h>\n#include <linux/kstrtox.h>", 1, true},
        {"drivers/char/random.c", "static void _get_random_bytes(void *buf, size_t len)\n{", "\n/* ===== detsim A3: deterministic virtual RNG (seed-derived per-task stream) ===== */\nstatic u64 detsim_rng_seed;\nstatic bool detsim_rng_global = true;\n\nstatic inline u64 detsim_mix64(u64 z)\n{\n	z += 0x9E3779B97F4A7C15ULL;\n	z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;\n	z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;\n	return z ^ (z >> 31);\n}\n\nstatic inline bool detsim_rng_on(void)\n{\n	return current->detsim_rng_active;\n}\n\nstatic u64 detsim_rng_next64(void)\n{\n	struct task_struct *t = current;\n	u64 c = ++t->detsim_rng_ctr;\n\n	return detsim_mix64(t->detsim_rng_key ^ (c * 0xD6E8FEB86659FD93ULL));\n}\n\nstatic void detsim_rng_fill(void *buf, size_t len)\n{\n	u8 *p = buf;\n\n	while (len) {\n		u64 v = detsim_rng_next64();\n		size_t n = min_t(size_t, len, 8);\n		size_t i;\n\n		for (i = 0; i < n; i++)\n			p[i] = (u8)(v >> (8 * i));\n		p += n;\n		len -= n;\n	}\n}\n\nvoid detsim_rng_fork(struct task_struct *parent, struct task_struct *child)\n{\n	if (!parent->detsim_rng_key)\n		return;\n	parent->detsim_rng_fork_seq++;\n	child->detsim_rng_key = detsim_mix64(parent->detsim_rng_key ^\n		((u64)parent->detsim_rng_fork_seq * 0xA24BAED4963EE407ULL));\n	child->detsim_rng_ctr = 0;\n	child->detsim_rng_fork_seq = 0;\n	child->detsim_rng_active = parent->detsim_rng_active;\n}\nEXPORT_SYMBOL_GPL(detsim_rng_fork);\n\nint detsim_rng_enable_task(struct task_struct *t, bool enable)\n{\n	if (enable) {\n		if (!detsim_rng_seed)\n			return -ENODEV;\n		if (!t->detsim_rng_key)\n			t->detsim_rng_key = detsim_mix64(detsim_rng_seed ^\n				((u64)t->pid << 32) ^ (u64)t->tgid);\n		t->detsim_rng_active = 1;\n	} else {\n		t->detsim_rng_active = 0;\n	}\n	return 0;\n}\nEXPORT_SYMBOL_GPL(detsim_rng_enable_task);\n\nstatic int __init detsim_rng_seed_setup(char *str)\n{\n	u64 v;\n\n	if (!kstrtoull(str, 0, &v)) {\n		detsim_rng_seed = v;\n		init_task.detsim_rng_key = detsim_mix64(v);\n		init_task.detsim_rng_ctr = 0;\n		init_task.detsim_rng_fork_seq = 0;\n		init_task.detsim_rng_active = detsim_rng_global;\n		pr_info(\"detsim_rng: seed=0x%llx scope=%s\\n\", (u64)v,\n			detsim_rng_global ? \"global\" : \"optin\");\n	}\n	return 0;\n}\nearly_param(\"detsim_rng.seed\", detsim_rng_seed_setup);\n\nstatic int __init detsim_rng_scope_setup(char *str)\n{\n	if (!strcmp(str, \"optin\")) {\n		detsim_rng_global = false;\n		init_task.detsim_rng_active = 0;\n	} else if (!strcmp(str, \"global\")) {\n		detsim_rng_global = true;\n		if (detsim_rng_seed)\n			init_task.detsim_rng_active = 1;\n	}\n	return 0;\n}\nearly_param(\"detsim_rng.scope\", detsim_rng_scope_setup);\n/* ===== end detsim A3 ===== */\n\nstatic void _get_random_bytes(void *buf, size_t len)\n{\n	if (detsim_rng_on()) {\n		detsim_rng_fill(buf, len);\n		return;\n	}", 1, true},
        {"drivers/char/random.c", "static ssize_t get_random_bytes_user(struct iov_iter *iter)\n{\n	u32 chacha_state[CHACHA_STATE_WORDS];\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t ret = 0, copied;\n\n	if (unlikely(!iov_iter_count(iter)))\n		return 0;\n", "static ssize_t detsim_rng_user_copy(struct iov_iter *iter)\n{\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t len = iov_iter_count(iter), ret = 0, copied;\n\n	while (len) {\n		size_t n = min_t(size_t, len, sizeof(block));\n\n		detsim_rng_fill(block, n);\n		copied = copy_to_iter(block, n, iter);\n		ret += copied;\n		if (copied != n)\n			break;\n		len -= n;\n		if (signal_pending(current)) {\n			if (!ret)\n				break;\n			break;\n		}\n		cond_resched();\n	}\n	memzero_explicit(block, sizeof(block));\n	return ret ? ret : -EFAULT;\n}\n\nstatic ssize_t get_random_bytes_user(struct iov_iter *iter)\n{\n	u32 chacha_state[CHACHA_STATE_WORDS];\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t ret = 0, copied;\n\n	if (unlikely(!iov_iter_count(iter)))\n		return 0;\n\n	if (detsim_rng_on())\n		return detsim_rng_user_copy(iter);\n", 1, false},
        {"drivers/char/random.c", "static ssize_t get_random_bytes_user(struct iov_iter *iter)\n{\n	struct chacha_state chacha_state;\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t ret = 0, copied;\n\n	if (unlikely(!iov_iter_count(iter)))\n		return 0;\n", "static ssize_t detsim_rng_user_copy(struct iov_iter *iter)\n{\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t len = iov_iter_count(iter), ret = 0, copied;\n\n	while (len) {\n		size_t n = min_t(size_t, len, sizeof(block));\n\n		detsim_rng_fill(block, n);\n		copied = copy_to_iter(block, n, iter);\n		ret += copied;\n		if (copied != n)\n			break;\n		len -= n;\n		if (signal_pending(current)) {\n			if (!ret)\n				break;\n			break;\n		}\n		cond_resched();\n	}\n	memzero_explicit(block, sizeof(block));\n	return ret ? ret : -EFAULT;\n}\n\nstatic ssize_t get_random_bytes_user(struct iov_iter *iter)\n{\n	struct chacha_state chacha_state;\n	u8 block[CHACHA_BLOCK_SIZE];\n	size_t ret = 0, copied;\n\n	if (unlikely(!iov_iter_count(iter)))\n		return 0;\n\n	if (detsim_rng_on())\n		return detsim_rng_user_copy(iter);\n", 1, false},
        {"drivers/char/random.c", "\tif (!crng_ready() && !(flags & GRND_INSECURE)) {\n\t\tif (flags & GRND_NONBLOCK)\n\t\t\treturn -EAGAIN;\n\t\tret = wait_for_random_bytes();\n\t\tif (unlikely(ret))\n\t\t\treturn ret;\n\t}\n", "\tif (!crng_ready() && !(flags & GRND_INSECURE) && !detsim_rng_on()) {\n\t\tif (flags & GRND_NONBLOCK)\n\t\t\treturn -EAGAIN;\n\t\tret = wait_for_random_bytes();\n\t\tif (unlikely(ret))\n\t\t\treturn ret;\n\t}\n", 1, true},
        {"drivers/char/random.c", "type get_random_ ##type(void)							\\\n{										\\\n	type ret;								\\\n	unsigned long flags;							\\", "type get_random_ ##type(void)							\\\n{										\\\n	type ret;								\\\n	unsigned long flags;							\\\n										\\\n	if (detsim_rng_on()) {							\\\n		detsim_rng_fill(&ret, sizeof(ret));				\\\n		return ret;							\\\n	}									\\", 1, true},
        {"kernel/fork.c", "	p = dup_task_struct(current, node);\n	if (!p)\n		goto fork_out;\n	p->flags &= ~PF_KTHREAD;", "	p = dup_task_struct(current, node);\n	if (!p)\n		goto fork_out;\n	detsim_rng_fork(current, p);\n	p->flags &= ~PF_KTHREAD;", 1, true},
        {"fs/proc/base.c", "static const struct file_operations proc_pid_set_comm_operations = {", "static int detsim_rng_proc_show(struct seq_file *m, void *v)\n{\n	struct inode *inode = m->private;\n	struct task_struct *p = get_proc_task(inode);\n\n	if (!p)\n		return -ESRCH;\n	seq_printf(m, \"%d\\n\", p->detsim_rng_active ? 1 : 0);\n	put_task_struct(p);\n	return 0;\n}\n\nstatic ssize_t detsim_rng_proc_write(struct file *file, const char __user *buf,\n				     size_t count, loff_t *offset)\n{\n	struct inode *inode = file_inode(file);\n	struct task_struct *p;\n	char kbuf[16];\n	int val, ret;\n\n	if (count == 0 || count >= sizeof(kbuf))\n		return -EINVAL;\n	if (copy_from_user(kbuf, buf, count))\n		return -EFAULT;\n	kbuf[count] = 0;\n	ret = kstrtoint(kbuf, 0, &val);\n	if (ret)\n		return ret;\n	p = get_proc_task(inode);\n	if (!p)\n		return -ESRCH;\n	if (!same_thread_group(current, p)) {\n		put_task_struct(p);\n		return -EINVAL;\n	}\n	ret = detsim_rng_enable_task(p, val != 0);\n	put_task_struct(p);\n	return ret ? ret : count;\n}\n\nstatic int detsim_rng_proc_open(struct inode *inode, struct file *filp)\n{\n	return single_open(filp, detsim_rng_proc_show, inode);\n}\n\nstatic const struct file_operations proc_pid_detsim_rng_operations = {\n	.open		= detsim_rng_proc_open,\n	.read		= seq_read,\n	.write		= detsim_rng_proc_write,\n	.llseek		= seq_lseek,\n	.release	= single_release,\n};\n\nstatic const struct file_operations proc_pid_set_comm_operations = {", 1, true},
        {"fs/proc/base.c", "	REG(\"comm\",      S_IRUGO|S_IWUSR, proc_pid_set_comm_operations),", "	REG(\"comm\",      S_IRUGO|S_IWUSR, proc_pid_set_comm_operations),\n	REG(\"detsim_rng\", S_IRUGO|S_IWUSR, proc_pid_detsim_rng_operations),", 1, true},
    };
    for (auto& p : patches) {
        std::string path = root + p.rel;
        std::string s = read_all(path);
        std::string old_s = p.old_s, new_s = p.new_s;
        if (s.find(new_s) != std::string::npos) { std::cout << "already patched: " << p.rel << "\n"; continue; }
        size_t pos = s.find(old_s);
        if (pos == std::string::npos) {
            if (p.must) { std::cerr << "PATTERN NOT FOUND in " << p.rel << "\n"; return 1; }
            std::cout << "anchor not found, skipped: " << p.rel << "\n"; continue;
        }
        int done = 0;
        while (pos != std::string::npos && (p.count <= 0 || done < p.count)) {
            s.replace(pos, old_s.size(), new_s);
            pos = s.find(old_s, pos + new_s.size());
            done++;
            if (p.count == 1) break;
        }
        write_all(path, s);
        std::cout << "patched: " << p.rel << "\n";
    }
    {
        std::string rs = read_all(root + "drivers/char/random.c");
        if (rs.find("detsim_rng_user_copy") == std::string::npos) {
            std::cerr << "PATTERN NOT FOUND in drivers/char/random.c: get_random_bytes_user header\n";
            return 1;
        }
    }
    std::cout << "DONE\n";
    return 0;
}

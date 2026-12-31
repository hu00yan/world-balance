#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <bpf/libbpf.h>
#include <bpf/bpf.h>
#include <sys/wait.h>

int main(int argc, char **argv)
{
	const char *objpath = argc > 1 ? argv[1] : "/fifo.bpf.o";
	struct bpf_object *obj;
	struct bpf_map *m;
	struct bpf_link *link;
	int err;

	obj = bpf_object__open_file(objpath, NULL);
	if (!obj) { fprintf(stderr, "open failed\n"); return 1; }
	err = bpf_object__load(obj);
	if (err) { fprintf(stderr, "load failed: %d\n", err); return 1; }
	m = bpf_object__find_map_by_name(obj, "detsim_fifo_ops");
	if (!m) { fprintf(stderr, "no struct_ops map\n"); return 1; }
	link = bpf_map__attach_struct_ops(m);
	if (!link) { fprintf(stderr, "attach failed: %s\n", strerror(errno)); return 1; }
	printf("SCX detsim_fifo attached\n");
	fflush(stdout);

	if (argc > 2) {
		/* run a command while the scheduler is active */
		pid_t pid = fork();
		if (pid == 0) {
			execvp(argv[2], &argv[2]);
			_exit(127);
		}
		int st = 0;
		waitpid(pid, &st, 0);
		printf("cmd exited %d\n", st);
	}

	/* dump the enqueue-order sequence recorded by the scheduler */
	struct bpf_map *seqmap = bpf_object__find_map_by_name(obj, "enq_seq");
	struct bpf_map *cntmap = bpf_object__find_map_by_name(obj, "enq_count");
	if (seqmap && cntmap) {
		unsigned long long cnt = 0;
		__u32 k = 0;
		bpf_map_lookup_elem(bpf_map__fd(cntmap), &k, &cnt);
		printf("enqueue count = %llu\n", cnt);
		unsigned long long n = cnt < 24 ? cnt : 24;
		printf("first %llu enqueued pids:", n);
		for (unsigned long long i = 0; i < n; i++) {
			__u32 idx = (__u32)i, pid = 0;
			if (bpf_map_lookup_elem(bpf_map__fd(seqmap), &idx, &pid) == 0)
				printf(" %u", pid);
		}
		printf("\n");
	}
	bpf_link__destroy(link);
	bpf_object__close(obj);
	return 0;
}

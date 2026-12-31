/* Load detsched.bpf.o, write cfg = {mode, seed}, attach, run a command, detach.
 * Usage: scxload2 <obj> <mode> <seed> <cmd> [args...]
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <bpf/libbpf.h>
#include <bpf/bpf.h>

int main(int argc, char **argv)
{
	struct bpf_object *obj;
	struct bpf_map *m;
	struct bpf_link *link;
	unsigned long long cfg[4] = {0, 0, 0, 0};
	int err, st = 0;
	pid_t pid;

	if (argc < 5) {
		fprintf(stderr, "usage: %s obj mode seed cmd...\n", argv[0]);
		return 2;
	}
	obj = bpf_object__open_file(argv[1], NULL);
	if (!obj) { fprintf(stderr, "open failed\n"); return 1; }
	err = bpf_object__load(obj);
	if (err) { fprintf(stderr, "load failed: %d\n", err); return 1; }

	cfg[0] = strtoull(argv[2], NULL, 0);
	cfg[1] = strtoull(argv[3], NULL, 0);
	m = bpf_object__find_map_by_name(obj, "cfg");
	if (!m) { fprintf(stderr, "no cfg map\n"); return 1; }
	for (unsigned i = 0; i < 2; i++) {
		unsigned k = i;
		if (bpf_map_update_elem(bpf_map__fd(m), &k, &cfg[i], BPF_ANY)) {
			fprintf(stderr, "cfg update failed: %s\n", strerror(errno));
			return 1;
		}
	}

	m = bpf_object__find_map_by_name(obj, "detsched_ops");
	if (!m) { fprintf(stderr, "no struct_ops map\n"); return 1; }
	link = bpf_map__attach_struct_ops(m);
	if (!link) { fprintf(stderr, "attach failed: %s\n", strerror(errno)); return 1; }
	printf("ATTACH mode=%llu seed=%llu\n", cfg[0], cfg[1]);
	fflush(stdout);

	pid = fork();
	if (pid == 0) {
		execvp(argv[4], &argv[4]);
		_exit(127);
	}
	waitpid(pid, &st, 0);
	printf("DETACH\n");
	fflush(stdout);
	bpf_link__destroy(link);
	bpf_object__close(obj);
	return 0;
}

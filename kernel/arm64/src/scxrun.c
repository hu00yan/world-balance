/* Load detsched.bpf.o via libbpf, write cfg={mode,seed}, attach, run cmd. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <bpf/libbpf.h>
#include <bpf/bpf.h>

int main(int argc, char **argv) {
    if (argc < 5) { fprintf(stderr, "usage: %s <obj> <mode> <seed> <cmd> [args...]\n", argv[0]); return 2; }
    const char *objp = argv[1];
    uint64_t mode = strtoull(argv[2], NULL, 0), seed = strtoull(argv[3], NULL, 0);
    struct bpf_object *obj = bpf_object__open_file(objp, NULL);
    if (!obj) { fprintf(stderr, "open failed\n"); return 1; }
    if (bpf_object__load(obj) != 0) { fprintf(stderr, "load failed\n"); return 1; }
    struct bpf_map *m = bpf_object__find_map_by_name(obj, "cfg");
    if (!m) { fprintf(stderr, "no cfg map\n"); return 1; }
    int fd = bpf_map__fd(m);
    for (uint32_t i = 0; i < 2; i++) {
        uint64_t v = i == 0 ? mode : seed;
        if (bpf_map_update_elem(fd, &i, &v, BPF_ANY) != 0) { fprintf(stderr, "cfg update failed\n"); return 1; }
    }
    m = bpf_object__find_map_by_name(obj, "detsched_ops");
    if (!m) { fprintf(stderr, "no struct_ops map\n"); return 1; }
    struct bpf_link *link = bpf_map__attach_struct_ops(m);
    if (!link) { fprintf(stderr, "attach failed\n"); return 1; }
    printf("ATTACH mode=%llu seed=%llu\n", (unsigned long long)mode, (unsigned long long)seed);
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) { execvp(argv[4], &argv[4]); perror("execvp"); _exit(127); }
    int st = 0; waitpid(pid, &st, 0);
    printf("DETACH\n"); fflush(stdout);
    bpf_link__destroy(link);
    bpf_object__close(obj);
    return 0;
}

// Load detsched.bpf.o via libbpf (dlopen), write cfg={mode,seed}, attach struct_ops,
// run a command, detach. Usage: scxrun <obj> <mode> <seed> <cmd> [args...]
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: %s <obj> <mode> <seed> <cmd> [args...]\n", argv[0]);
        return 2;
    }
    const char* objp = argv[1];
    uint64_t mode = std::strtoull(argv[2], nullptr, 0);
    uint64_t seed = std::strtoull(argv[3], nullptr, 0);
    std::vector<char*> cmd;
    for (int i = 4; i < argc; i++) cmd.push_back(argv[i]);
    cmd.push_back(nullptr);

    void* lib = dlopen("libbpf.so.1", RTLD_NOW);
    if (!lib) { std::printf("dlopen libbpf failed\n"); return 1; }
    auto open_file = (void* (*)(const char*, void*))dlsym(lib, "bpf_object__open_file");
    auto load = (int (*)(void*))dlsym(lib, "bpf_object__load");
    auto close_obj = (void (*)(void*))dlsym(lib, "bpf_object__close");
    auto find_map = (void* (*)(void*, const char*))dlsym(lib, "bpf_object__find_map_by_name");
    auto map_fd = (int (*)(void*))dlsym(lib, "bpf_map__fd");
    auto map_update = (int (*)(int, const void*, const void*, uint32_t))dlsym(lib, "bpf_map_update_elem");
    auto attach_ops = (void* (*)(void*))dlsym(lib, "bpf_map__attach_struct_ops");
    auto link_destroy = (void (*)(void*))dlsym(lib, "bpf_link__destroy");
    if (!open_file || !load || !close_obj || !find_map || !map_fd || !map_update || !attach_ops || !link_destroy) {
        std::printf("libbpf symbols missing\n");
        return 1;
    }

    void* obj = open_file(objp, nullptr);
    if (!obj) { std::printf("open failed\n"); return 1; }
    if (load(obj) != 0) { std::printf("load failed\n"); return 1; }

    void* m = find_map(obj, "cfg");
    if (!m) { std::printf("no cfg map\n"); return 1; }
    int fd = map_fd(m);
    uint64_t vals[2] = {mode, seed};
    for (uint32_t i = 0; i < 2; i++) {
        if (map_update(fd, &i, &vals[i], 0) != 0) { std::printf("cfg update failed\n"); return 1; }
    }

    m = find_map(obj, "detsched_ops");
    if (!m) { std::printf("no struct_ops map\n"); return 1; }
    void* link = attach_ops(m);
    if (!link) { std::printf("attach failed\n"); return 1; }
    std::printf("ATTACH mode=%llu seed=%llu\n", (unsigned long long)mode, (unsigned long long)seed);
    std::fflush(stdout);

    pid_t pid = fork();
    if (pid == 0) {
        execvp(cmd[0], cmd.data());
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    std::printf("DETACH\n");
    std::fflush(stdout);
    link_destroy(link);
    close_obj(obj);
    return 0;
}

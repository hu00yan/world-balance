// b3 serq: boot the b3 initrd with a TCP serial chardev, inject stdin once stty_ok appears.
// Usage: serq <log> <input> <timeout_s> [extra qemu args...]
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <random>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static double now_s() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
static bool contains(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }
static std::string read_log(const std::string& log) {
    FILE* f = fopen(log.c_str(), "rb");
    if (!f) return "";
    std::string s;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    return s;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::fprintf(stderr, "usage: serq <log> <input> <timeout_s> [extra...]\n"); return 2; }
    std::string log = argv[1], inp = argv[2];
    double tmo = std::atof(argv[3]);
    std::vector<std::string> extra;
    for (int i = 4; i < argc; i++) extra.push_back(argv[i]);
    std::mt19937 rng(std::random_device{}());
    int port = 20000 + (int)(rng() % 20000);
    const char* home = getenv("HOME");
    if (home) { if (chdir((std::string(home) + "/detsim-b3").c_str()) != 0) {} }
    unlink(log.c_str());
    std::vector<std::string> cmd = {"qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
                                    "-m", "512", "-display", "none", "-no-reboot", "-nodefaults", "-rtc",
                                    "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd",
                                    "initrd.cpio.gz", "-cpu", "qemu64,-rdrand,-rdseed", "-append",
                                    "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=serial",
                                    "-chardev", "socket,id=c0,host=127.0.0.1,port=" + std::to_string(port) + ",server=on,wait=off",
                                    "-serial", "chardev:c0"};
    for (auto& e : extra) cmd.push_back(e);
    pid_t pid = fork();
    if (pid == 0) {
        FILE* err = fopen("/tmp/serq.stderr", "wb");
        if (err) { dup2(fileno(err), 1); dup2(fileno(err), 2); fclose(err); }
        std::vector<char*> av;
        for (auto& c : cmd) av.push_back(const_cast<char*>(c.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    int s = -1;
    for (int i = 0; i < 100; i++) {
        s = socket(AF_INET, SOCK_STREAM, 0);
        struct sockaddr_in sa;
        std::memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons((uint16_t)port);
        inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
        if (connect(s, (struct sockaddr*)&sa, sizeof sa) == 0) break;
        close(s);
        s = -1;
        struct timespec ts = {0, 50 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    if (s < 0) {
        std::printf("no connect\n");
        kill(pid, SIGKILL);
        int st = 0;
        waitpid(pid, &st, 0);
        return 1;
    }
    FILE* f = fopen(log.c_str(), "wb");
    double t0 = now_s();
    bool sent = false;
    while (now_s() - t0 < tmo) {
        char buf[65536];
        struct timeval tv = {0, 20 * 1000};
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s, &set);
        if (select(s + 1, &set, nullptr, nullptr, &tv) > 0) {
            ssize_t n = recv(s, buf, sizeof buf, MSG_DONTWAIT);
            if (n <= 0) break;
            fwrite(buf, 1, (size_t)n, f);
            fflush(f);
        }
        std::string data = read_log(log);
        if (!sent && contains(data, "stty_ok")) {
            if (!inp.empty()) { ssize_t ignored = send(s, inp.data(), inp.size(), 0); (void)ignored; }
            sent = true;
        }
        if (contains(data, "INIT_DONE")) break;
        int st = 0;
        if (waitpid(pid, &st, WNOHANG) == pid) break;
    }
    struct timespec ts = {0, 200 * 1000 * 1000};
    nanosleep(&ts, nullptr);
    kill(pid, SIGKILL);
    int st = 0;
    waitpid(pid, &st, 0);
    fclose(f);
    struct stat sb;
    long long bytes = stat(log.c_str(), &sb) == 0 ? (long long)sb.st_size : -1;
    std::printf("serq_done sent=%s logbytes=%lld poll=%d\n", sent ? "True" : "False", bytes, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    return 0;
}

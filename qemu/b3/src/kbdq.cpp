// b3 kbdq: boot the b3 initrd with a QMP socket, optionally inject sendkeys once KBD_READY appears.
// Usage: kbdq <log> <timeout_s> [--send] [extra qemu args...]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static double now_s() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static bool contains(const std::string& hay, const char* needle) {
    return hay.find(needle) != std::string::npos;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::fprintf(stderr, "usage: kbdq <log> <timeout_s> [--send] [extra...]\n"); return 2; }
    std::string log = argv[1];
    double tmo = std::atof(argv[2]);
    bool sendkeys = false;
    std::vector<std::string> extra;
    for (int i = 3; i < argc; i++) {
        if (std::string(argv[i]) == "--send") sendkeys = true;
        else extra.push_back(argv[i]);
    }
    const char* home = getenv("HOME");
    if (home && chdir((std::string(home) + "/detsim-b3").c_str()) != 0) { /* run in cwd if absent */ }
    unlink(log.c_str());
    std::string qmp = "/tmp/qmp-b3-" + std::to_string(getpid()) + ".sock";
    std::vector<std::string> cmd = {"qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
                                    "-m", "512", "-display", "none", "-no-reboot", "-nodefaults", "-rtc",
                                    "base=2000-01-01T00:00:00", "-kernel", "vmlinuz-virt", "-initrd",
                                    "initrd.cpio.gz", "-cpu", "qemu64,-rdrand,-rdseed", "-append",
                                    "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=kbd", "-serial",
                                    "file:" + log, "-qmp", "unix:" + qmp + ",server=on,wait=off"};
    for (auto& e : extra) cmd.push_back(e);
    pid_t pid = fork();
    if (pid == 0) {
        FILE* err = fopen("/tmp/kbdq.stderr", "wb");
        if (err) { dup2(fileno(err), 2); fclose(err); }
        std::vector<char*> av;
        for (auto& c : cmd) av.push_back(const_cast<char*>(c.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    double t0 = now_s();
    bool sent = false;
    int qs = -1;
    FILE* qf = nullptr;
    auto q = [&](const std::string& json) -> std::string {
        fwrite((json + "\n").c_str(), 1, json.size() + 1, qf);
        fflush(qf);
        char buf[1024];
        if (!fgets(buf, sizeof buf, qf)) return "";
        return buf;
    };
    auto read_log = [&]() -> std::string {
        FILE* f = fopen(log.c_str(), "rb");
        if (!f) return "";
        std::string s;
        char buf[4096];
        size_t n;
        while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
        fclose(f);
        return s;
    };
    while (now_s() - t0 < tmo) {
        std::string data = read_log();
        if (sendkeys && qs < 0) {
            qs = socket(AF_UNIX, SOCK_STREAM, 0);
            struct sockaddr_un sa;
            std::memset(&sa, 0, sizeof sa);
            sa.sun_family = AF_UNIX;
            std::snprintf(sa.sun_path, sizeof sa.sun_path, "%s", qmp.c_str());
            if (connect(qs, (struct sockaddr*)&sa, sizeof sa) == 0) {
                qf = fdopen(qs, "r+");
                q("{\"execute\": \"qmp_capabilities\"}");
            } else {
                close(qs);
                qs = -1;
            }
        }
        if (sendkeys && qs >= 0 && !sent && contains(data, "KBD_READY")) {
            for (const char* k : {"a", "b", "c", "d"}) {
                std::string r = q(std::string("{\"execute\": \"human-monitor-command\", \"arguments\": {\"command-line\": \"sendkey ") + k + "\"}}");
                std::printf("qmp %s %.120s", k, r.c_str());
                if (r.empty() || r.back() != '\n') std::printf("\n");
                struct timespec ts = {0, 50 * 1000 * 1000};
                nanosleep(&ts, nullptr);
            }
            sent = true;
        }
        if (contains(data, "INIT_DONE")) break;
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) == pid) break;
        struct timespec ts = {0, 50 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    struct timespec ts = {0, 200 * 1000 * 1000};
    nanosleep(&ts, nullptr);
    kill(pid, SIGKILL);
    int status = 0;
    waitpid(pid, &status, 0);
    struct stat st;
    long long bytes = stat(log.c_str(), &st) == 0 ? (long long)st.st_size : -1;
    std::printf("kbdq_done sent=%s bytes=%lld\n", sent ? "True" : "False", bytes);
    return 0;
}

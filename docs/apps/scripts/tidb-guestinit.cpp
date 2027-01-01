// tidbguest: /init for a shared-clock gated QEMU guest that runs one TiDB component
// (pd / tikv / tidb) or the SQL client, and gates time via /dev/ttyS1.
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static int64_t clock_now() {
    struct timespec ts;
    syscall(228, 1, &ts);
    return (int64_t)ts.tv_nsec + (int64_t)ts.tv_sec * 1000000000LL;
}

static std::vector<std::pair<std::string, std::string>> cmdline() {
    std::vector<std::pair<std::string, std::string>> out;
    std::string b;
    wbu::read_file("/proc/cmdline", b);
    for (auto& f : wbu::split_ws(b)) {
        size_t i = f.find('=');
        if (i != std::string::npos && i > 0) out.push_back({f.substr(0, i), f.substr(i + 1)});
    }
    return out;
}
static std::string cmdline_get(const std::vector<std::pair<std::string, std::string>>& v, const std::string& k) {
    for (auto& kv : v)
        if (kv.first == k) return kv.second;
    return "";
}

static void mount_all() {
    mkdir("/proc", 0555);
    mkdir("/sys", 0555);
    mkdir("/dev", 0755);
    mkdir("/data", 0755);
    mkdir("/tmp", 0777);
    syscall(165, "proc", "/proc", "proc", 0, "");
    syscall(165, "sysfs", "/sys", "sysfs", 0, "");
    syscall(165, "devtmpfs", "/dev", "devtmpfs", 0, "");
    syscall(165, "tmpfs", "/data", "tmpfs", 0, "size=6144m");
    syscall(165, "tmpfs", "/tmp", "tmpfs", 0, "size=512m");
}

static void load_modules() {
    std::string dir = "/lib/modules/6.6.134-0-virt";
    for (const char* m : {"failover", "net_failover", "virtio_net"}) {
        std::string path = dir + "/" + m + ".ko";
        int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            std::printf("MODERR open %s\n", path.c_str());
            continue;
        }
        char dummy = 0;
        long e = syscall(313, fd, &dummy, 0);
        if (e != 0) std::printf("MODERR finit %s\n", path.c_str());
        close(fd);
    }
}

static void setup_net(const std::string& ip) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) { std::printf("NET_ERR socket\n"); return; }
    struct Ifreq {
        char name[16];
        union {
            struct sockaddr addr;
            struct {
                unsigned short family;
                unsigned short port;
                unsigned char addr[4];
                unsigned char zero[8];
            } in;
            short flags;
        } u;
        char pad[8];
    } ifr;
    std::memset(&ifr, 0, sizeof ifr);
    std::strncpy(ifr.name, "eth0", 15);
    unsigned a = 0, b = 0, c = 0, d = 0;
    std::sscanf(ip.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d);
    ifr.u.in.family = AF_INET;
    ifr.u.in.addr[0] = (unsigned char)a;
    ifr.u.in.addr[1] = (unsigned char)b;
    ifr.u.in.addr[2] = (unsigned char)c;
    ifr.u.in.addr[3] = (unsigned char)d;
    if (ioctl(fd, 0x8916, &ifr) != 0) std::printf("NET_ERR addr\n");
    struct {
        char name[16];
        short flags;
        char pad[22];
    } iff;
    std::memset(&iff, 0, sizeof iff);
    std::strncpy(iff.name, "eth0", 15);
    ioctl(fd, 0x8913, &iff);
    iff.flags |= 1;
    ioctl(fd, 0x8914, &iff);
    std::memset(&iff, 0, sizeof iff);
    std::strncpy(iff.name, "lo", 15);
    ioctl(fd, 0x8913, &iff);
    iff.flags |= 1;
    ioctl(fd, 0x8914, &iff);
    // readback
    struct {
        char name[16];
        unsigned short family, port;
        unsigned char addr[4];
        unsigned char zero[8];
        char pad[8];
    } ifq;
    std::memset(&ifq, 0, sizeof ifq);
    std::strncpy(ifq.name, "eth0", 15);
    ioctl(fd, 0x8915, &ifq);
    std::printf("NET_READY ip=%s readback=%d.%d.%d.%d\n", ip.c_str(), ifq.addr[0], ifq.addr[1], ifq.addr[2],
                ifq.addr[3]);
    std::fflush(stdout);
    close(fd);
}

static bool tcp_connect(const std::string& addr, int timeout_ms) {
    size_t colon = addr.rfind(':');
    if (colon == std::string::npos) return false;
    std::string host = addr.substr(0, colon);
    int port = std::atoi(addr.substr(colon + 1).c_str());
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return false;
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1) {
        struct addrinfo hints;
        std::memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), nullptr, &hints, &res) != 0 || !res) { close(fd); return false; }
        sa.sin_addr = ((struct sockaddr_in*)res->ai_addr)->sin_addr;
        freeaddrinfo(res);
    }
    bool ok = connect(fd, (struct sockaddr*)&sa, sizeof sa) == 0;
    close(fd);
    return ok;
}

static void wait_tcp(const std::string& addr) {
    for (int i = 0; i < 200000; i++) {
        if (tcp_connect(addr, 200)) return;
        usleep(100000);
    }
}

static void governor(int id) {
    int fd = open("/dev/ttyS1", O_RDWR);
    if (fd < 0) { std::printf("GOV_ERR open ttyS1\n"); return; }
    FILE* f = fdopen(fd, "r+");
    auto send = [&](const wbu::Json& j) {
        std::string line = j.dump() + "\n";
        fwrite(line.data(), 1, line.size(), f);
        fflush(f);
    };
    bool freeze = false;
    int64_t base = clock_now();
    {
        wbu::Json hello = wbu::Json::object();
        hello.set("type", wbu::Json::string("hello"));
        hello.set("id", wbu::Json::integer(id));
        hello.set("base", wbu::Json::integer(base));
        send(hello);
    }
    char buf[65536];
    while (fgets(buf, sizeof buf, f)) {
        std::string line = buf;
        wbu::Json c;
        if (!wbu::json_parse(line, c)) continue;
        std::string cmd = c.at("cmd").str_or("");
        if (cmd == "sync") {
            base = clock_now();
            wbu::Json m = wbu::Json::object();
            m.set("type", wbu::Json::string("sync"));
            m.set("id", wbu::Json::integer(id));
            m.set("base", wbu::Json::integer(base));
            send(m);
            continue;
        }
        if (cmd == "freeze") {
            freeze = c.at("freeze").bool_or(false);
            wbu::Json m = wbu::Json::object();
            m.set("type", wbu::Json::string("frozen"));
            m.set("id", wbu::Json::integer(id));
            m.set("frozen", wbu::Json::boolean(freeze));
            send(m);
            continue;
        }
        if (cmd != "runto") continue;
        int64_t target = c.at("target").i64_or(0);
        if (!freeze) {
            while (clock_now() < target) sched_yield();
        }
        wbu::Json m = wbu::Json::object();
        m.set("type", wbu::Json::string("done"));
        m.set("id", wbu::Json::integer(id));
        m.set("at", wbu::Json::integer(clock_now() - base));
        send(m);
    }
}

int main() {
    mount_all();
    load_modules();
    auto cl = cmdline();
    std::string role = cmdline_get(cl, "role");
    int id = std::atoi(cmdline_get(cl, "id").c_str());
    std::string ip = cmdline_get(cl, "ip");
    if (ip.empty()) ip = "10.0.0." + std::to_string(id + 1);
    setup_net(ip);
    std::printf("GUEST_START role=%s id=%d ip=%s\n", role.c_str(), id, ip.c_str());
    std::fflush(stdout);
    std::thread([id]() { governor(id); }).detach();

    std::string bin;
    std::vector<std::string> args;
    if (role == "pd") {
        bin = "/pd-server";
        args = {"--name=pd-0", "--data-dir=/data/pd", "--client-urls=http://0.0.0.0:2379",
                "--advertise-client-urls=http://" + ip + ":2379", "--peer-urls=http://0.0.0.0:2380",
                "--advertise-peer-urls=http://" + ip + ":2380", "--initial-cluster=pd-0=http://" + ip + ":2380",
                "--log-level=warn", "--log-file="};
    } else if (role == "tikv") {
        wait_tcp("10.0.0.1:2379");
        bin = "/tikv-server";
        args = {"--pd-endpoints=10.0.0.1:2379", "--addr=" + ip + ":20160", "--advertise-addr=" + ip + ":20160",
                "--status-addr=" + ip + ":20180", "--data-dir=/data/tikv", "--log-level=warn"};
    } else if (role == "tidb") {
        wait_tcp("10.0.0.1:2379");
        bin = "/tidb-server";
        args = {"-store=tikv", "-path=10.0.0.1:2379", "-status=10080", "-advertise-address=" + ip, "-P", "4000",
                "-host=0.0.0.0", "-lease=0"};
    } else if (role == "client") {
        std::thread([]() {
            sleep(3);
            for (const char* a : {"10.0.0.1:2379", "10.0.0.2:20160", "10.0.0.3:4000", "10.0.0.2:2379",
                                  "10.0.0.1:4000"}) {
                if (tcp_connect(a, 1500)) std::printf("DIAG dial %s OK\n", a);
                else std::printf("DIAG dial %s ERR\n", a);
                std::fflush(stdout);
            }
        }).detach();
        bin = "/wbsql";
        args = {"root@tcp(10.0.0.3:4000)/?timeout=10s&readTimeout=30s&writeTimeout=30s", "7"};
    } else {
        std::printf("UNKNOWN role %s\n", role.c_str());
        for (;;) sleep(3600);
    }
    std::printf("COMPONENT_START role=%s bin=%s\n", role.c_str(), bin.c_str());
    std::fflush(stdout);
    auto run_once = [&]() {
        pid_t pid = fork();
        if (pid == 0) {
            setenv("TZ", "UTC", 1);
            setenv("HOME", "/tmp", 1);
            std::vector<char*> av;
            av.push_back(const_cast<char*>(bin.c_str()));
            for (auto& a : args) av.push_back(const_cast<char*>(a.c_str()));
            av.push_back(nullptr);
            execv(bin.c_str(), av.data());
            _exit(127);
        }
        int st = 0;
        waitpid(pid, &st, 0);
        std::printf("COMPONENT_EXIT role=%s err=%d\n", role.c_str(), WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        std::fflush(stdout);
    };
    if (role == "tikv" || role == "tidb") {
        std::thread([&]() {
            for (int i = 0; i < 8; i++) {
                run_once();
                std::printf("COMPONENT_RESTART role=%s n=%d\n", role.c_str(), i + 1);
                std::fflush(stdout);
                sleep(1);
            }
        }).detach();
    } else {
        std::thread([&]() { run_once(); }).detach();
    }
    for (;;) sleep(3600);
}

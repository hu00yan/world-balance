// eBPFOS redis-get repro + selected/peer pipelined GET benchmark (C++ port).
// Self-contained RESP helpers; the fixed binary payload is the deterministic 256-byte value.
#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static std::string binary_value() {
    std::string v;
    for (int i = 0; i < 256; i++) v.push_back((char)((i * 31) % 251));
    return v;
}
static const std::string BINARY = "detsim:binary";

static std::string request(const std::string& cmd, const std::string& key, const std::string& val = "") {
    std::vector<std::string> parts = {cmd, key};
    if (!val.empty()) parts.push_back(val);
    std::string r = "*" + std::to_string(parts.size()) + "\r\n";
    for (auto& p : parts) r += "$" + std::to_string(p.size()) + "\r\n" + p + "\r\n";
    return r;
}

static int connect_to(const char* host, int port, int timeout_ms = 5000) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, host, &sa.sin_addr);
    struct timeval tv = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    if (connect(fd, (struct sockaddr*)&sa, sizeof sa) != 0) { close(fd); return -1; }
    return fd;
}

static bool read_line(FILE* f, std::string& out) {
    char buf[4096];
    if (!fgets(buf, sizeof buf, f)) return false;
    out = buf;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
    return true;
}

static bool response(FILE* f, std::string& value) {
    std::string line;
    if (!read_line(f, line)) return false;
    if (line.empty()) return false;
    if (line[0] == '+') { value = line.substr(1); return true; }
    if (line[0] == '-') { value = ""; return false; }
    if (line[0] == '$') {
        long n = std::atol(line.c_str() + 1);
        if (n < 0) { value.clear(); return true; }
        std::string buf((size_t)n + 2, 0);
        if (fread(&buf[0], 1, (size_t)n + 2, f) != (size_t)n + 2) return false;
        value = buf.substr(0, (size_t)n);
        return true;
    }
    value = line;
    return true;
}

static bool command(int port, const std::string& cmd, const std::string& key, std::string& out_value) {
    int fd = connect_to("127.0.0.1", port);
    if (fd < 0) return false;
    FILE* f = fdopen(fd, "r+");
    std::string req = request(cmd, key);
    fwrite(req.data(), 1, req.size(), f);
    fflush(f);
    bool ok = response(f, out_value);
    fclose(f);
    return ok;
}

static double bench(int port, int total = 30000, int batch = 500) {
    int fd = connect_to("127.0.0.1", port);
    if (fd < 0) return -1;
    FILE* f = fdopen(fd, "r+");
    std::string req = request("GET", BINARY);
    std::string bv = binary_value();
    std::string chunk;
    for (int i = 0; i < batch; i++) chunk += req;
    auto start = std::chrono::steady_clock::now();
    int done = 0;
    while (done < total) {
        if (fwrite(chunk.data(), 1, chunk.size(), f) != chunk.size()) break;
        fflush(f);
        for (int i = 0; i < batch; i++) {
            std::string v;
            if (!response(f, v) || v != bv) { fclose(f); return -1; }
        }
        done += batch;
    }
    double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    fclose(f);
    return (double)total / dt;
}

static void ip_link_up() {
    std::system("/bin/busybox ip link set lo up >/dev/null 2>&1");
}

int main(int argc, char** argv) {
    mkdir("/output", 0755);
    if (argc > 1 && std::string(argv[1]) == "selected") {
        std::string reply, value;
        if (!command(6380, "GET", BINARY, value)) { std::printf("selected get failed\n"); return 1; }
        std::printf("selected value bytes=%zu\n", value.size());
        double r1 = bench(6379, 4000), r2 = bench(6380, 4000);
        std::printf("warmup selected=%.1f peer=%.1f\n", r1, r2);
        return 0;
    }
    ip_link_up();
    mkdir("/sys/fs/cgroup/redis", 0755);
    std::vector<pid_t> servers;
    for (int port : {6379, 6380}) {
        std::string dir = "/tmp/redis-" + std::to_string(port);
        mkdir(dir.c_str(), 0755);
        pid_t pid = fork();
        if (pid == 0) {
            std::string log = "/output/server-" + std::to_string(port) + ".log";
            FILE* lf = fopen(log.c_str(), "w");
            if (lf) { dup2(fileno(lf), 1); dup2(fileno(lf), 2); fclose(lf); }
            execl("/usr/local/bin/redis-server", "redis-server", "--bind", "127.0.0.1", "--port",
                  std::to_string(port).c_str(), "--save", "", "--appendonly", "no", "--daemonize", "no", "--dir",
                  dir.c_str(), (char*)nullptr);
            _exit(127);
        }
        servers.push_back(pid);
        bool ready = false;
        for (int i = 0; i < 100 && !ready; i++) {
            int fd = connect_to("127.0.0.1", port, 100);
            if (fd >= 0) {
                FILE* f = fdopen(fd, "r+");
                std::string req = request("SET", BINARY, binary_value());
                fwrite(req.data(), 1, req.size(), f);
                fflush(f);
                std::string v;
                ready = response(f, v) && v == "OK";
                fclose(f);
            }
            if (!ready) usleep(50000);
        }
        if (!ready) { std::printf("Redis did not start on %d\n", port); return 1; }
        std::printf("redis-server port=%d pid=%d ready\n", port, (int)pid);
    }
    std::vector<std::string> runs;
    for (int i = 0; i < 3; i++) {
        double selected = bench(6379);
        double peer = bench(6380);
        char buf[256];
        std::snprintf(buf, sizeof buf, "{\"selected_rps\": %.1f, \"peer_rps\": %.1f}", selected, peer);
        runs.push_back(buf);
        std::printf("run%d %s\n", i, buf);
    }
    for (pid_t p : servers) { kill(p, SIGTERM); }
    for (pid_t p : servers) { waitpid(p, nullptr, 0); }
    rmdir("/sys/fs/cgroup/redis");
    return 0;
}

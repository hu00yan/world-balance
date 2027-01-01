// Deterministic memcached text-protocol client: 100 sets, 100 gets, incr, half deletes, shutdown.
// Usage: mc_client [port]
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "../../../tools/wb_util.hpp"

static int fd = -1;

static void send_line(const std::string& s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t n = write(fd, s.data() + off, s.size() - off);
        if (n <= 0) return;
        off += (size_t)n;
    }
}

static std::string read_until(const std::string& marker) {
    std::string buf;
    char tmp[65536];
    while (buf.find(marker) == std::string::npos) {
        ssize_t n = recv(fd, tmp, sizeof tmp, 0);
        if (n <= 0) break;
        buf.append(tmp, (size_t)n);
    }
    return buf;
}

int main(int argc, char** argv) {
    int port = argc > 1 ? std::atoi(argv[1]) : 11311;
    fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (connect(fd, (struct sockaddr*)&sa, sizeof sa) != 0) {
        std::printf("connect failed\n");
        return 1;
    }
    for (int i = 0; i < 100; i++) {
        std::string one = "v" + std::to_string(1000 + i).substr(1) + "-";
        char pre[16];
        std::snprintf(pre, sizeof pre, "v%03d-", i);
        std::string val;
        while (val.size() < 256) val += pre;
        val = val.substr(0, 256);
        char cmd[64];
        std::snprintf(cmd, sizeof cmd, "set k%03d 0 0 256\r\n", i);
        send_line(std::string(cmd) + val + "\r\n");
        std::string r = read_until("\r\n");
        if (r.rfind("STORED", 0) != 0) { std::printf("set failed: %s\n", r.c_str()); return 1; }
        (void)one;
    }
    for (int i = 0; i < 100; i++) {
        char cmd[64];
        std::snprintf(cmd, sizeof cmd, "get k%03d\r\n", i);
        send_line(cmd);
        std::string r = read_until("END\r\n");
        char expect[64];
        std::snprintf(expect, sizeof expect, "VALUE k%03d 0 256", i);
        if (r.find(expect) == std::string::npos) { std::printf("get failed: %s\n", r.c_str()); return 1; }
    }
    send_line("set ctr 0 0 1\r\n0\r\n");
    if (read_until("\r\n").rfind("STORED", 0) != 0) { std::printf("ctr set failed\n"); return 1; }
    for (int i = 0; i < 20; i++) {
        send_line("incr ctr 1\r\n");
        std::string r = read_until("\r\n");
        if (wbu::trim(r) != std::to_string(i + 1)) { std::printf("incr failed: %s\n", r.c_str()); return 1; }
    }
    for (int i = 0; i < 100; i += 2) {
        char cmd[64];
        std::snprintf(cmd, sizeof cmd, "delete k%03d\r\n", i);
        send_line(cmd);
        std::string r = read_until("\r\n");
        if (r.rfind("DELETED", 0) != 0) { std::printf("delete failed: %s\n", r.c_str()); return 1; }
    }
    send_line("get k000 k001 k002\r\n");
    std::string r = read_until("END\r\n");
    if (r.find("VALUE k001") == std::string::npos || r.find("VALUE k000") != std::string::npos) {
        std::printf("multi-get check failed\n");
        return 1;
    }
    send_line("shutdown\r\n");
    // wait for the server to close the connection (shutdown consumed) so the traced
    // server is quiescent before the driver's wake connect
    struct timeval tv = {0, 200000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    char drain[1024];
    while (recv(fd, drain, sizeof drain, 0) > 0) {}
    close(fd);
    std::string h = wbu::sha256_hex("ok").substr(0, 8);
    std::printf("CLIENT_DONE %s\n", h.c_str());
    return 0;
}

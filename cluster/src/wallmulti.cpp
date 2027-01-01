// wallmulti.cpp — control arm (ported from Go cmd/wallmulti): two independent
// processes, real UDP loopback, host wall clock in every trace line. Same seed
// and protocol as the deterministic arms, but no shared logical clock.
#include "dkernel.hpp"
#include "../../tools/wb_util.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {


int64_t wall_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

}  // namespace

int main(int argc, char** argv) {
    std::string mode;
    int port = 17001;
    uint64_t seed = 7;
    int n = 100;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        while (a.size() > 1 && a[0] == '-' && a[1] == '-') a = a.substr(1);
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "-mode") mode = val();
        else if (a == "-port") port = std::atoi(val().c_str());
        else if (a == "-seed") seed = std::strtoull(val().c_str(), nullptr, 10);
        else if (a == "-n") n = std::atoi(val().c_str());
    }
    dkernel::Trace tr;
    dkernel::Stream rng(seed, 0, 0x99);
    if (mode == "server") {
        int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return 1;
        struct sockaddr_in addr;
        std::memset(&addr, 0, sizeof addr);
        addr.sin_family = AF_INET;
        addr.sin_port = htons((uint16_t)port);
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::bind(fd, (struct sockaddr*)&addr, sizeof addr) != 0) {
            std::fprintf(stderr, "listen failed\n");
            return 1;
        }
        char buf[256];
        int got = 0;
        while (true) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            ssize_t nr = ::recvfrom(fd, buf, sizeof buf - 1, 0, (struct sockaddr*)&from, &fl);
            if (nr < 0) continue;
            int64_t mono = wall_ns();
            std::string msg(buf, (size_t)nr);
            tr.Add(std::to_string(mono) + "|server|RX " + msg);
            if (msg == "END") break;
            got++;
            std::string reply = "ACK " + msg;
            ::sendto(fd, reply.data(), reply.size(), 0, (struct sockaddr*)&from, fl);
            tr.Add(std::to_string(wall_ns()) + "|server|TX " + reply);
        }
        tr.Add(std::to_string(wall_ns()) + "|server|END rx=" + std::to_string(got));
        std::printf("WALL_HASH node=server events=%zu fnv1a=%016llx\n", tr.lines.size(),
                    (unsigned long long)tr.FNV());
        wbu::write_file("wall-server.trace", tr.Text());
        return 0;
    }
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return 1;
    struct sockaddr_in dst;
    std::memset(&dst, 0, sizeof dst);
    dst.sin_family = AF_INET;
    dst.sin_port = htons((uint16_t)port);
    dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    char buf[256];
    for (int seq = 0; seq < n; seq++) {
        uint64_t payload = rng.Next();
        char reqb[96];
        std::snprintf(reqb, sizeof reqb, "REQ-%d-%016llx", seq, (unsigned long long)payload);
        std::string req = reqb;
        tr.Add(std::to_string(wall_ns()) + "|client|TX " + req);
        ::sendto(fd, req.data(), req.size(), 0, (struct sockaddr*)&dst, sizeof dst);
        struct timeval tv;
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        ssize_t nr = ::recvfrom(fd, buf, sizeof buf - 1, 0, (struct sockaddr*)&from, &fl);
        if (nr < 0) {
            tr.Add(std::to_string(wall_ns()) + "|client|MISS " + std::to_string(seq));
            continue;
        }
        tr.Add(std::to_string(wall_ns()) + "|client|RX " + std::string(buf, (size_t)nr));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    tr.Add(std::to_string(wall_ns()) + "|client|TX END");
    ::sendto(fd, "END", 3, 0, (struct sockaddr*)&dst, sizeof dst);
    std::printf("WALL_HASH node=client events=%zu fnv1a=%016llx\n", tr.lines.size(),
                (unsigned long long)tr.FNV());
    wbu::write_file("wall-client.trace", tr.Text());
    return 0;
}

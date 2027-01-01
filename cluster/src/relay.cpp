// relay.cpp — TCP frame relay with optional deterministic loss/delay
// (ported from Go cluster/raft/relay/main.go).
//   relay <seed> <portA> <portB> <dropA 0|1> <delay_us>
#include "../../tools/wb_util.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

using namespace wbu;

namespace {

bool lost(u64 seed, int seq) { return splitmix64(seed * 1000003ULL + (u64)seq) % 5 == 0; }

bool read_n(int fd, char* buf, size_t n) {
    size_t got = 0;
    while (got < n) {
        ssize_t r = ::recv(fd, buf + got, n - got, 0);
        if (r <= 0) return false;
        got += (size_t)r;
    }
    return true;
}

bool read_frame(int fd, std::string& out) {
    unsigned char hdr[4];
    if (!read_n(fd, (char*)hdr, 4)) return false;
    uint32_t n = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
    if (n > 70000) return false;
    out.assign(n, '\0');
    if (n == 0) return true;
    return read_n(fd, &out[0], n);
}

bool write_frame(int fd, const std::string& b) {
    unsigned char hdr[4];
    uint32_t n = (uint32_t)b.size();
    hdr[0] = (unsigned char)(n >> 24);
    hdr[1] = (unsigned char)(n >> 16);
    hdr[2] = (unsigned char)(n >> 8);
    hdr[3] = (unsigned char)n;
    size_t off = 0;
    std::string all(hdr, hdr + 4);
    all += b;
    while (off < all.size()) {
        ssize_t w = ::send(fd, all.data() + off, all.size() - off, 0);
        if (w <= 0) return false;
        off += (size_t)w;
    }
    return true;
}

// find "REQ-<digits>" anywhere in frame
bool req_seq(const std::string& b, int& out) {
    for (size_t i = 0; i + 4 <= b.size(); i++) {
        if (b[i] == 'R' && b[i + 1] == 'E' && b[i + 2] == 'Q' && b[i + 3] == '-') {
            size_t j = i + 4;
            while (j < b.size() && b[j] >= '0' && b[j] <= '9') j++;
            if (j > i + 4) {
                out = std::atoi(b.substr(i + 4, j - i - 4).c_str());
                return true;
            }
        }
    }
    return false;
}

int listen_port(int port) {
    int fd = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(fd, (struct sockaddr*)&sa, sizeof sa);
    ::listen(fd, 4);
    return fd;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 6) {
        std::fprintf(stderr, "usage: relay <seed> <portA> <portB> <dropA> <delay_us>\n");
        return 2;
    }
    u64 seed = std::strtoull(argv[1], nullptr, 10);
    int portA = std::atoi(argv[2]);
    int portB = std::atoi(argv[3]);
    bool dropA = std::string(argv[4]) == "1";
    int delayUs = std::atoi(argv[5]);
    int la = listen_port(portA);
    int lb = listen_port(portB);
    int ca = -1, cb = -1;
    std::thread ta([&]() { ca = ::accept(la, nullptr, nullptr); });
    std::thread tb([&]() { cb = ::accept(lb, nullptr, nullptr); });
    ta.join();
    tb.join();
    std::atomic<int> done{0};
    std::thread ab([&]() {
        int dropped = 0, fwd = 0;
        std::string b;
        while (read_frame(ca, b)) {
            if (dropA) {
                int seq;
                if (req_seq(b, seq) && lost(seed, seq)) {
                    dropped++;
                    std::printf("DROP REQ-%d\n", seq);
                    continue;
                }
            }
            if (delayUs > 0) usleep((useconds_t)delayUs);
            if (!write_frame(cb, b)) break;
            fwd++;
        }
        std::printf("A->B closed fwd=%d dropped=%d\n", fwd, dropped);
        done++;
    });
    std::thread ba([&]() {
        int fwd = 0;
        std::string b;
        while (read_frame(cb, b)) {
            if (delayUs > 0) usleep((useconds_t)delayUs);
            if (!write_frame(ca, b)) break;
            fwd++;
        }
        std::printf("B->A closed fwd=%d\n", fwd);
        done++;
    });
    while (done.load() < 2) usleep(10000);
    ab.join();
    ba.join();
    return 0;
}

// Deterministic C++ stdlib workload (replaces the CPython stdlib pilot).
// Parts: json (canonical dump), hashlib (sha256 over a payload), urandom, socket (loopback echo),
// threads (4-way sha256), mp (fork + pipe). Each part reduces to a sha256 hex digest;
// the final line is `WB_DONE <sha256[:16]>`. The ssl part of the Python original is gone with the
// Python runtime (no TLS dependency in this C++ workload).
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static std::string h(const std::string& s) { return wbu::sha256_hex(s); }

static std::string part_json() {
    wbu::Rng rng(1234);
    wbu::Json obj = wbu::Json::object();
    wbu::Json n = wbu::Json::array();
    for (int i = 0; i < 128; i++) n.push(wbu::Json::integer(i));
    obj.set("n", n);
    wbu::Json vals = wbu::Json::array();
    for (int i = 0; i < 64; i++) {
        double r = (double)(rng.next() % 1000000000000ULL) / 1e12;
        vals.push(wbu::Json::number(r));
    }
    obj.set("vals", vals);
    wbu::Json nested = wbu::Json::object();
    wbu::Json a = wbu::Json::array();
    for (int i = 0; i < 32; i++) {
        wbu::Json e = wbu::Json::object();
        e.set("k", wbu::Json::integer(i));
        e.set("s", wbu::Json::string("v" + std::to_string(i)));
        a.push(e);
    }
    nested.set("a", a);
    nested.set("ok", wbu::Json::boolean(true));
    obj.set("nested", nested);
    obj.set("unicode", wbu::Json::string("世界-balance-é"));
    return h(obj.dump());
}

static std::string part_hashlib() {
    std::string data;
    for (int i = 0; i < 100; i++) data += "world-balance deterministic payload";
    std::string out = h(data) + "," + h(data + "#1") + "," + h(data + "#2") + "," + h(data + "#3");
    return h(out);
}

static std::string part_urandom() {
    unsigned char buf[64];
    FILE* f = fopen("/dev/urandom", "rb");
    if (f) {
        size_t n = fread(buf, 1, sizeof buf, f);
        fclose(f);
        (void)n;
    }
    return h(std::string((const char*)buf, sizeof buf));
}

static std::string part_socket() {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(12843);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    bind(srv, (struct sockaddr*)&sa, sizeof sa);
    listen(srv, 1);
    std::string req_hash;
    std::thread server([&]() {
        int conn = accept(srv, nullptr, nullptr);
        std::string buf;
        char tmp[65536];
        while (buf.size() < 65536) {
            ssize_t n = recv(conn, tmp, 65536 - buf.size(), 0);
            if (n <= 0) break;
            buf.append(tmp, (size_t)n);
        }
        req_hash = h(buf);
        ssize_t w = send(conn, req_hash.data(), req_hash.size(), 0);
        (void)w;
        close(conn);
    });
    std::string payload;
    for (int i = 0; i < 65536; i++) payload.push_back((char)((i * 31) % 251));
    int c = socket(AF_INET, SOCK_STREAM, 0);
    connect(c, (struct sockaddr*)&sa, sizeof sa);
    ssize_t w = send(c, payload.data(), payload.size(), 0);
    (void)w;
    std::string reply;
    char tmp[64];
    while (reply.size() < 64) {
        ssize_t n = recv(c, tmp, 64 - reply.size(), 0);
        if (n <= 0) break;
        reply.append(tmp, (size_t)n);
    }
    close(c);
    server.join();
    close(srv);
    if (reply != req_hash || req_hash != h(payload)) return "MISMATCH";
    return h(reply);
}

static std::string part_threads() {
    std::string payload;
    for (int i = 0; i < 4096; i++) payload += "threaded-data";
    std::vector<std::string> parts(4);
    std::vector<std::thread> ts;
    for (int i = 0; i < 4; i++) {
        ts.emplace_back([&, i]() { parts[i] = h(payload.substr((size_t)i * 1024, 1024)); });
    }
    for (auto& t : ts) t.join();
    std::string all;
    for (auto& p : parts) all += p;
    return h(all);
}

static std::string part_mp() {
    std::string items;
    for (int i = 0; i < 16; i++) items += h("item-" + std::to_string(i));
    int to_child[2], from_child[2];
    if (pipe(to_child) != 0 || pipe(from_child) != 0) return "PIPE_ERR";
    pid_t pid = fork();
    if (pid == 0) {
        close(to_child[1]);
        close(from_child[0]);
        char buf[4096];
        ssize_t n = read(to_child[0], buf, sizeof buf);
        std::string got(buf, n > 0 ? (size_t)n : 0);
        std::string out = h(got);
        ssize_t w = write(from_child[1], out.data(), out.size());
        (void)w;
        _exit(0);
    }
    close(to_child[0]);
    close(from_child[1]);
    ssize_t w = write(to_child[1], items.data(), items.size());
    (void)w;
    close(to_child[1]);
    std::string out;
    char buf[1024];
    ssize_t n = read(from_child[0], buf, sizeof buf);
    if (n > 0) out.assign(buf, (size_t)n);
    close(from_child[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return h(items + out);
}

int main(int argc, char** argv) {
    std::vector<std::string> order = {"json", "hashlib", "urandom", "socket", "mp", "threads"};
    std::vector<std::pair<std::string, std::string>> parts;
    std::vector<std::string> only;
    if (argc > 1) {
        for (auto& s : wbu::split(argv[1], ',')) only.push_back(s);
    }
    for (auto& k : order) {
        if (!only.empty()) {
            bool want = false;
            for (auto& o : only) if (o == k) want = true;
            if (!want) continue;
        }
        std::string v;
        if (k == "json") v = part_json();
        else if (k == "hashlib") v = part_hashlib();
        else if (k == "urandom") v = part_urandom();
        else if (k == "socket") v = part_socket();
        else if (k == "mp") v = part_mp();
        else if (k == "threads") v = part_threads();
        parts.push_back({k, v});
        std::printf("%-8s %s\n", k.c_str(), v.c_str());
    }
    std::string all;
    for (size_t i = 0; i < parts.size(); i++) {
        if (i) all += "|";
        all += parts[i].first + "=" + parts[i].second;
    }
    std::printf("WB_DONE %s\n", h(all).substr(0, 16).c_str());
    return 0;
}

// raft_host.hpp — QMP/serial guest transport and TCP relay shared by the Raft
// QEMU coordinators (ported from the Python coordinators' use of
// cluster/scripts/coord_qemu.py).
#pragma once

#include "../../tools/wb_util.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace rafthost {

using namespace wbu;

inline double wall_s() {
    static auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

inline int connect_unix_retry(const std::string& path, double timeout_s, bool slow) {
    auto start = std::chrono::steady_clock::now();
    while (true) {
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd, (struct sockaddr*)&addr, sizeof addr) == 0) {
            struct timeval tv;
            tv.tv_sec = 60;
            tv.tv_usec = 0;
            ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            return fd;
        }
        ::close(fd);
        double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeout_s) return -1;
        usleep(slow ? 50000 : 200000);
    }
}

inline bool send_all(int fd, const std::string& s) {
    size_t off = 0;
    while (off < s.size()) {
        ssize_t w = ::write(fd, s.data() + off, s.size() - off);
        if (w <= 0) return false;
        off += (size_t)w;
    }
    return true;
}

struct LineReader {
    int fd = -1;
    std::string buf;
    bool read_line(std::string& out) {
        while (true) {
            auto nl = buf.find('\n');
            if (nl != std::string::npos) {
                out = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                return true;
            }
            char tmp[65536];
            ssize_t r = ::read(fd, tmp, sizeof tmp);
            if (r <= 0) return false;
            buf.append(tmp, (size_t)r);
        }
    }
};

struct QMP {
    int fd = -1;
    LineReader r;
    bool open(const std::string& path, double timeout = 120) {
        fd = connect_unix_retry(path, timeout, false);
        if (fd < 0) return false;
        r.fd = fd;
        std::string line;
        if (!r.read_line(line)) return false;
        Json j;
        if (!json_parse(line, j)) return false;
        Json req = Json::object();
        req.set("execute", Json::string("qmp_capabilities"));
        send_all(fd, req.dump() + "\n");
        return true;
    }
    bool cmd(const std::string& name, const Json& args, Json& out) {
        Json req = Json::object();
        req.set("execute", Json::string(name));
        if (!args.is_null()) req.set("arguments", args);
        if (!send_all(fd, req.dump() + "\n")) return false;
        while (true) {
            std::string line;
            if (!r.read_line(line)) return false;
            Json obj;
            if (!json_parse(line, obj)) continue;
            if (obj.get("return") || obj.get("error")) {
                out = obj;
                return true;
            }
        }
    }
    bool simple(const std::string& name) {
        Json out;
        return cmd(name, Json::null(), out);
    }
    std::string hmp(const std::string& line) {
        Json args = Json::object();
        args.set("command-line", Json::string(line));
        Json out;
        cmd("human-monitor-command", args, out);
        const Json* v = out.get("return");
        return v && v->is_str() ? v->str : "";
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

struct Serial {
    int fd = -1;
    LineReader r;
    bool open(const std::string& path, double timeout = 180) {
        fd = connect_unix_retry(path, timeout, true);
        if (fd < 0) return false;
        r.fd = fd;
        return true;
    }
    bool send(const Json& j) { return send_all(fd, j.dump() + "\n"); }
    bool recv(Json& out) {
        while (true) {
            std::string line;
            if (!r.read_line(line)) return false;
            line = trim(line);
            if (line.empty()) continue;
            if (json_parse(line, out)) return true;
        }
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

struct Guest {
    int id = 0;
    std::string ser_path, qmp_path, console;
    FILE* logf = nullptr;
    pid_t pid = -1;
    QMP qmp;
    Serial serial;
    i64 base = 0;
    bool dead = false;
    bool has_vmstate = false;
};

inline std::string read_text(const std::string& path) {
    std::string s;
    read_file(path, s);
    return s;
}

inline void spawn_guest(Guest& g, int gid, const std::string& outdir, const std::string& qemu,
                        const std::string& kernel, const std::string& initrd, int ports_base, int nports,
                        const std::string& append, int shift, bool vmstate, const std::string& tag) {
    g.id = gid;
    char sp[160], qp[160];
    std::snprintf(sp, sizeof sp, "/tmp/%s-%d-%d-ser.sock", tag.c_str(), (int)::getpid(), gid);
    std::snprintf(qp, sizeof qp, "/tmp/%s-%d-%d-qmp.sock", tag.c_str(), (int)::getpid(), gid);
    g.ser_path = sp;
    g.qmp_path = qp;
    remove_file(g.ser_path);
    remove_file(g.qmp_path);
    g.console = outdir + "/node" + std::to_string(gid) + ".log";
    std::vector<std::string> cmd = {qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
                                    "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
                                    "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
                                    "-kernel", kernel, "-initrd", initrd,
                                    "-cpu", "qemu64,-rdrand,-rdseed",
                                    "-icount", "shift=" + std::to_string(shift) + ",sleep=off,align=off",
                                    "-append", append,
                                    "-serial", "file:" + g.console,
                                    "-chardev", "socket,id=gs" + std::to_string(gid) + ",path=" + g.ser_path +
                                                    ",server=on,wait=off",
                                    "-serial", "chardev:gs" + std::to_string(gid),
                                    "-qmp", "unix:" + g.qmp_path + ",server=on,wait=off"};
    if (vmstate) {
        std::string disk = outdir + "/vmstate_" + std::to_string(gid) + ".qcow2";
        remove_file(disk);
        std::string qimg = which("qemu-img");
        if (qimg.empty()) qimg = join_path(dir_name(qemu), "qemu-img");
        std::string o;
        run_capture({qimg, "create", "-f", "qcow2", disk, "64M"}, o);
        cmd.push_back("-drive");
        cmd.push_back("file=" + disk + ",if=none,id=vmstate" + std::to_string(gid) + ",format=qcow2");
        cmd.push_back("-device");
        cmd.push_back("ide-hd,drive=vmstate" + std::to_string(gid));
        g.has_vmstate = true;
    }
    int port = ports_base + gid;
    cmd.push_back("-netdev");
    cmd.push_back("socket,id=n" + std::to_string(gid) + ",connect=127.0.0.1:" + std::to_string(port));
    cmd.push_back("-device");
    {
        char mac[64];
        std::snprintf(mac, sizeof mac, "virtio-net-pci,netdev=n%d,mac=52:54:00:12:34:%02x", gid, gid + 1);
        cmd.push_back(mac);
    }
    (void)nports;
    std::string errpath = outdir + "/qemu" + std::to_string(gid) + ".stderr";
    g.logf = std::fopen(errpath.c_str(), "wb");
    pid_t pid = ::fork();
    if (pid == 0) {
        if (g.logf) {
            ::dup2(::fileno(g.logf), 1);
            ::dup2(::fileno(g.logf), 2);
        }
        std::vector<char*> cargs;
        for (auto& a : cmd) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    g.pid = pid;
}

inline void kill_guest(Guest& g) {
    g.serial.close();
    g.qmp.close();
    if (g.pid > 0) {
        ::kill(g.pid, SIGKILL);
        int st = 0;
        ::waitpid(g.pid, &st, 0);
        g.pid = -1;
    }
    if (g.logf) {
        std::fclose(g.logf);
        g.logf = nullptr;
    }
    remove_file(g.ser_path);
    remove_file(g.qmp_path);
}

// in-process TCP listeners + frame broadcast relay
struct TcpRelay {
    std::vector<int> listeners;
    std::vector<int> conns;
    std::vector<std::atomic<bool>*> alive;
    std::mutex mu;
    std::vector<std::thread> threads;

    static std::string host_of(const std::string& peer) {
        auto c = peer.find(':');
        return c == std::string::npos ? peer : peer.substr(0, c);
    }
    void listen_on(const std::vector<int>& ports) {
        for (int p : ports) {
            // CLOEXEC: forked QEMU guests must not inherit the relay listeners, or an orphaned
            // guest would keep the port bound and a later coordinator run would fail to bind.
            int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
            int one = 1;
            ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
            struct sockaddr_in sa;
            std::memset(&sa, 0, sizeof sa);
            sa.sin_family = AF_INET;
            sa.sin_port = htons((uint16_t)p);
            sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            if (::bind(fd, (struct sockaddr*)&sa, sizeof sa) != 0) {
                std::fprintf(stderr, "relay bind failed port %d\n", p);
                ::close(fd);
                continue;
            }
            ::listen(fd, 4);
            listeners.push_back(fd);
        }
    }
    void start() {
        for (int ls : listeners) {
            int c = ::accept4(ls, nullptr, nullptr, SOCK_CLOEXEC);
            if (c < 0) continue;
            conns.push_back(c);
            alive.push_back(new std::atomic<bool>(true));
        }
        for (size_t i = 0; i < conns.size(); i++) {
            threads.emplace_back([this, i]() {
                unsigned char hdr[4];
                while (true) {
                    size_t got = 0;
                    while (got < 4) {
                        ssize_t r = ::recv(conns[i], hdr + got, 4 - got, 0);
                        if (r <= 0) return;
                        got += (size_t)r;
                    }
                    uint32_t n = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) |
                                 ((uint32_t)hdr[2] << 8) | hdr[3];
                    std::string data(n, '\0');
                    size_t off = 0;
                    while (off < n) {
                        ssize_t r = ::recv(conns[i], &data[off], n - off, 0);
                        if (r <= 0) return;
                        off += (size_t)r;
                    }
                    std::lock_guard<std::mutex> lk(mu);
                    for (size_t j = 0; j < conns.size(); j++) {
                        if (j == i || !alive[j]->load()) continue;
                        std::string all((char*)hdr, 4);
                        all += data;
                        size_t o = 0;
                        while (o < all.size()) {
                            ssize_t w = ::send(conns[j], all.data() + o, all.size() - o, MSG_NOSIGNAL);
                            if (w <= 0) break;
                            o += (size_t)w;
                        }
                    }
                }
            });
        }
    }
    void stop() {
        for (auto a : alive) a->store(false);
        // shutdown(2) wakes a recv() blocked in a relay thread; close() alone does not.
        for (int c : conns) {
            ::shutdown(c, SHUT_RDWR);
            ::close(c);
        }
        for (int l : listeners) {
            ::shutdown(l, SHUT_RDWR);
            ::close(l);
        }
        for (auto& t : threads)
            if (t.joinable()) t.join();
    }
};

}  // namespace rafthost

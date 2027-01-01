// Shared-clock gated 4-guest TiDB cluster (pd / tikv / tidb / SQL client).
// Each guest runs /init (guestinit) and answers the governor JSON protocol on its serial socket;
// the coordinator advances a single virtual deadline D in slice_ms steps and QMP-stops every guest
// as soon as its governor reaches D.
#include <arpa/inet.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static double now_s() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

struct Options {
    std::string out, kernel, initrd, qemu = "qemu-system-x86_64", cpu = "Haswell-noTSX,-rdrand,-rdseed";
    int seed = 7, slice_ms = 20, max_virtual_ms = 60000, shift = 0, port_base = 17401;
    int progress_every = 20;
    bool debug = false;
    double slice_wall_s = 60.0, max_wall_s = 900.0;
    std::string sleepmode = "on", fault_role;
    int fault_from_ms = 0, fault_to_ms = 0;
};

static int listen_port(int port) {
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in sa;
    std::memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    bind(s, (struct sockaddr*)&sa, sizeof sa);
    listen(s, 1);
    return s;
}

struct QMP {
    int fd = -1;
    FILE* f = nullptr;
    bool open(const std::string& path, double timeout = 120) {
        double t0 = now_s();
        while (now_s() - t0 < timeout) {
            if (wbu::path_exists(path)) {
                fd = socket(AF_UNIX, SOCK_STREAM, 0);
                struct sockaddr_un sa;
                std::memset(&sa, 0, sizeof sa);
                sa.sun_family = AF_UNIX;
                std::snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path.c_str());
                if (connect(fd, (struct sockaddr*)&sa, sizeof sa) == 0) {
                    f = fdopen(fd, "r+");
                    cmd("qmp_capabilities", "");
                    return true;
                }
                close(fd);
                fd = -1;
            }
            usleep(20000);
        }
        return false;
    }
    std::string cmd(const std::string& execute, const std::string& arguments) {
        if (!f) return "";
        std::string line = "{\"execute\": \"" + execute + "\"";
        if (!arguments.empty()) line += ", \"arguments\": " + arguments;
        line += "}\n";
        fwrite(line.data(), 1, line.size(), f);
        fflush(f);
        char buf[4096];
        while (fgets(buf, sizeof buf, f)) {
            std::string msg(buf);
            if (msg.find("\"return\"") != std::string::npos || msg.find("\"error\"") != std::string::npos) return msg;
        }
        return "";
    }
    void close_conn() {
        if (f) fclose(f);
        f = nullptr;
        fd = -1;
    }
};

struct Serial {
    int fd = -1;
    bool open(const std::string& path, double timeout = 180) {
        double t0 = now_s();
        while (now_s() - t0 < timeout) {
            if (wbu::path_exists(path)) {
                fd = socket(AF_UNIX, SOCK_STREAM, 0);
                struct sockaddr_un sa;
                std::memset(&sa, 0, sizeof sa);
                sa.sun_family = AF_UNIX;
                std::snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path.c_str());
                if (connect(fd, (struct sockaddr*)&sa, sizeof sa) == 0) {
                    f = fdopen(fd, "r+");
                    return true;
                }
                close(fd);
                fd = -1;
            }
            usleep(20000);
        }
        return false;
    }
    FILE* f = nullptr;
    bool send_json(const wbu::Json& j) {
        if (!f) return false;
        std::string line = j.dump() + "\n";
        if (fwrite(line.data(), 1, line.size(), f) != line.size()) return false;
        fflush(f);
        return true;
    }
    bool recv_json(wbu::Json& out) {
        if (!f) return false;
        char buf[65536];
        while (fgets(buf, sizeof buf, f)) {
            std::string line = buf;
            if (wbu::trim(line).empty()) continue;
            if (wbu::json_parse(line, out)) return true;
        }
        return false;
    }
    void close_conn() {
        if (f) fclose(f);
        f = nullptr;
        fd = -1;
    }
};

struct Guest {
    std::string role;
    int mem = 0;
    pid_t pid = -1;
    std::string ser_path, qmp_path, console, sock_path;
    int listen_fd = -1;
    int conn_fd = -1;
    QMP q;
    Serial sock;
    int64_t base = 0;
    bool dead = false;
    bool alive = true;
};

static std::string slurp(const std::string& path) {
    std::string s;
    wbu::read_file(path, s);
    return s;
}

static std::string arg_value(int argc, char** argv, const std::string& flag, const std::string& def) {
    for (int i = 1; i + 1 < argc; i++)
        if (argv[i] == flag) return argv[i + 1];
    return def;
}
static bool arg_flag(int argc, char** argv, const std::string& flag) {
    for (int i = 1; i < argc; i++)
        if (argv[i] == flag) return true;
    return false;
}

int main(int argc, char** argv) {
    Options o;
    std::string here = wbu::dir_name(wbu::exe_dir());
    o.out = arg_value(argc, argv, "--out", here + "/out/run0");
    o.kernel = arg_value(argc, argv, "--kernel", here + "/cache/vmlinuz-virt");
    o.initrd = arg_value(argc, argv, "--initrd", here + "/tidb_initrd.cpio.gz");
    o.qemu = arg_value(argc, argv, "--qemu", o.qemu);
    o.cpu = arg_value(argc, argv, "--cpu", o.cpu);
    o.seed = std::atoi(arg_value(argc, argv, "--seed", "7").c_str());
    o.slice_ms = std::atoi(arg_value(argc, argv, "--slice-ms", "20").c_str());
    o.max_virtual_ms = std::atoi(arg_value(argc, argv, "--max-virtual-ms", "60000").c_str());
    o.shift = std::atoi(arg_value(argc, argv, "--shift", "0").c_str());
    o.port_base = std::atoi(arg_value(argc, argv, "--port-base", "17401").c_str());
    o.debug = arg_flag(argc, argv, "--debug");
    o.slice_wall_s = std::atof(arg_value(argc, argv, "--slice-wall-s", "60.0").c_str());
    o.max_wall_s = std::atof(arg_value(argc, argv, "--max-wall-s", "900.0").c_str());
    o.progress_every = std::atoi(arg_value(argc, argv, "--progress-every", "20").c_str());
    o.sleepmode = arg_value(argc, argv, "--sleepmode", "on");
    o.fault_role = arg_value(argc, argv, "--fault-role", "");
    o.fault_from_ms = std::atoi(arg_value(argc, argv, "--fault-from-ms", "0").c_str());
    o.fault_to_ms = std::atoi(arg_value(argc, argv, "--fault-to-ms", "0").c_str());
    wbu::make_dirs(o.out);

    struct Role { const char* name; int mem; };
    std::vector<Role> roles = {{"pd", 1024}, {"tikv", 4096}, {"tidb", 3072}, {"client", 512}};
    int n = (int)roles.size();
    std::vector<int> listeners(n);
    for (int i = 0; i < n; i++) listeners[i] = listen_port(o.port_base + i);

    std::vector<Guest> qs(n);
    for (int gid = 0; gid < n; gid++) {
        Guest& g = qs[gid];
        g.role = roles[gid].name;
        g.mem = roles[gid].mem;
        std::string pid = std::to_string(getpid());
        g.ser_path = "/tmp/tc-" + pid + "-" + std::to_string(gid) + "-ser.sock";
        g.qmp_path = "/tmp/tc-" + pid + "-" + std::to_string(gid) + "-qmp.sock";
        unlink(g.ser_path.c_str());
        unlink(g.qmp_path.c_str());
        std::string ip = "10.0.0." + std::to_string(gid + 1);
        g.console = o.out + "/" + g.role + ".log";
        char append[512];
        std::snprintf(append, sizeof append,
                      "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog role=%s id=%d ip=%s seed=%d",
                      g.role.c_str(), gid, ip.c_str(), o.seed);
        char chardev[256], mac[64], netdev[128];
        std::snprintf(chardev, sizeof chardev, "socket,id=gs%d,path=%s,server=on,wait=off", gid, g.ser_path.c_str());
        std::snprintf(mac, sizeof mac, "virtio-net-pci,netdev=n%d,mac=52:54:00:12:34:%02x", gid, gid + 1);
        std::snprintf(netdev, sizeof netdev, "socket,id=n%d,connect=127.0.0.1:%d", gid, o.port_base + gid);
        std::string icount = "shift=" + std::to_string(o.shift) + ",sleep=" + o.sleepmode + ",align=off";
        std::vector<std::string> cmd = {o.qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1", "-m",
                                        std::to_string(g.mem), "-display", "none", "-no-reboot", "-nodefaults", "-monitor",
                                        "none", "-rtc", "base=2000-01-01T00:00:00", "-kernel", o.kernel, "-initrd",
                                        here + "/initrd-" + g.role + ".cpio.gz", "-cpu", o.cpu, "-icount", icount,
                                        "-append", append, "-serial", "file:" + g.console, "-chardev", chardev,
                                        "-serial", "chardev:gs" + std::to_string(gid), "-qmp",
                                        "unix:" + g.qmp_path + ",server=on,wait=off", "-netdev", netdev, "-device", mac};
        pid_t pid_child = fork();
        if (pid_child == 0) {
            std::string errpath = o.out + "/qemu" + std::to_string(gid) + ".stderr";
            int efd = open(errpath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (efd >= 0) {
                dup2(efd, 1);
                dup2(efd, 2);
                close(efd);
            }
            std::vector<char*> av;
            for (auto& c : cmd) av.push_back(const_cast<char*>(c.c_str()));
            av.push_back(nullptr);
            execvp(av[0], av.data());
            _exit(127);
        }
        g.pid = pid_child;
    }

    // relay: accept one connection per guest, then pump length-prefixed frames between all others
    std::vector<int> conns(n, -1);
    for (int i = 0; i < n; i++) {
        conns[i] = accept(listeners[i], nullptr, nullptr);
        qs[i].conn_fd = conns[i];
    }
    std::vector<std::atomic<bool>> alive_flags(n);
    for (int i = 0; i < n; i++) alive_flags[i] = true;
    std::vector<std::thread> pumps;
    for (int i = 0; i < n; i++) {
        pumps.emplace_back([&, i]() {
            int fd = conns[i];
            while (true) {
                unsigned char hdr[4];
                size_t got = 0;
                while (got < 4) {
                    ssize_t r = recv(fd, hdr + got, 4 - got, 0);
                    if (r <= 0) return;
                    got += (size_t)r;
                }
                uint32_t len = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
                std::string data;
                data.resize(len);
                size_t off = 0;
                while (off < len) {
                    ssize_t r = recv(fd, &data[off], len - off, 0);
                    if (r <= 0) return;
                    off += (size_t)r;
                }
                for (int j = 0; j < n; j++) {
                    if (j == i || !alive_flags[j].load()) continue;
                    std::string frame((const char*)hdr, 4);
                    frame += data;
                    size_t w = 0;
                    while (w < frame.size()) {
                        ssize_t r = send(conns[j], frame.data() + w, frame.size() - w, 0);
                        if (r <= 0) break;
                        w += (size_t)r;
                    }
                }
            }
        });
    }
    for (auto& t : pumps) t.detach();

    for (auto& g : qs) {
        g.q.open(g.qmp_path);
        g.sock.open(g.ser_path);
    }
    for (auto& g : qs) {
        wbu::Json h;
        while (g.sock.recv_json(h)) {
            if (h.at("type").str_or("") == "hello") break;
        }
        g.base = h.at("base").i64_or(0);
        g.q.cmd("stop", "");
    }
    for (auto& g : qs) {
        g.q.cmd("cont", "");
        wbu::Json m = wbu::Json::object();
        m.set("cmd", wbu::Json::string("sync"));
        g.sock.send_json(m);
    }
    for (auto& g : qs) {
        wbu::Json r;
        while (g.sock.recv_json(r)) {
            if (r.at("type").str_or("") == "sync") {
                g.base = r.at("base").i64_or(0);
                break;
            }
        }
        g.q.cmd("stop", "");
    }

    int64_t slice_ns = (int64_t)o.slice_ms * 1000000LL;
    int64_t max_ns = (int64_t)o.max_virtual_ms * 1000000LL;
    int64_t D = 0;
    int64_t max_skew = 0;
    double t0 = now_s();
    int64_t fault_from = (int64_t)o.fault_from_ms * 1000000LL;
    int64_t fault_to = (int64_t)o.fault_to_ms * 1000000LL;
    bool fault_done = false;
    while (D < max_ns) {
        std::string cli = slurp(qs[3].console);
        if (cli.find("SQL rows=") != std::string::npos) break;
        int frozen_idx = -1;
        if (!o.fault_role.empty() && D >= fault_from && D < fault_to) {
            for (int i = 0; i < n; i++)
                if (qs[i].role == o.fault_role) frozen_idx = i;
        }
        std::vector<int> active;
        for (int i = 0; i < n; i++)
            if (!qs[i].dead && i != frozen_idx) active.push_back(i);
        if (frozen_idx >= 0 && !fault_done) {
            qs[frozen_idx].q.cmd("stop", "");
            std::printf("FAULT_FREEZE role=%s virtual_ms=%lld wall_s=%.1f\n", o.fault_role.c_str(),
                        (long long)(D / 1000000), now_s() - t0);
            std::fflush(stdout);
            fault_done = true;
        }
        D += slice_ns;
        for (int i : active) {
            qs[i].q.cmd("cont", "");
            wbu::Json m = wbu::Json::object();
            m.set("cmd", wbu::Json::string("runto"));
            m.set("target", wbu::Json::integer(qs[i].base + D));
            qs[i].sock.send_json(m);
        }
        std::vector<std::atomic<bool>> done(active.size());
        std::vector<int64_t> at_values(active.size(), -1);
        std::vector<std::thread> waiters;
        for (size_t k = 0; k < active.size(); k++) {
            done[k] = false;
            waiters.emplace_back([&, k]() {
                int i = active[k];
                wbu::Json r;
                while (qs[i].sock.recv_json(r)) {
                    if (r.at("type").str_or("") == "done") {
                        qs[i].q.cmd("stop", "");
                        at_values[k] = r.at("at").i64_or(0);
                        break;
                    }
                }
                done[k] = true;
            });
        }
        double slice_deadline = now_s() + o.slice_wall_s;
        bool stalled = false;
        while (now_s() < slice_deadline) {
            bool all_done = true;
            for (size_t k = 0; k < active.size(); k++)
                if (!done[k].load()) all_done = false;
            if (all_done) break;
            usleep(5000);
        }
        for (size_t k = 0; k < active.size(); k++)
            if (!done[k].load()) stalled = true;
        for (auto& t : waiters) {
            if (t.joinable()) t.detach();
        }
        if (stalled) {
            std::printf("STALL D=%lld wall_s=%.1f\n", (long long)(D / 1000000), now_s() - t0);
            std::fflush(stdout);
            break;
        }
        int64_t mn = -1, mx = -1;
        for (auto v : at_values) {
            if (v < 0) continue;
            if (mn < 0 || v < mn) mn = v;
            if (mx < 0 || v > mx) mx = v;
        }
        if (mx >= 0) {
            int64_t skew = mx - mn;
            if (skew > max_skew) max_skew = skew;
            if (o.debug && D <= slice_ns * 12) {
                std::printf("SLICE D=%lld skew_ms=%.0f ats_ms={", (long long)(D / 1000000), skew / 1e6);
                for (size_t k = 0; k < active.size(); k++) {
                    if (at_values[k] < 0) continue;
                    std::printf("%s%d: %.0f", k ? ", " : "", active[k], at_values[k] / 1e6);
                }
                std::printf("}\n");
                std::fflush(stdout);
            }
        }
        if (o.progress_every > 0 && (D / slice_ns) % o.progress_every == 0) {
            std::printf("PROGRESS D=%lld wall_s=%.1f\n", (long long)(D / 1000000), now_s() - t0);
            std::fflush(stdout);
        }
        if (now_s() - t0 > o.max_wall_s) {
            std::printf("WALL_LIMIT D=%lld wall_s=%.1f\n", (long long)(D / 1000000), now_s() - t0);
            std::fflush(stdout);
            break;
        }
    }
    double wall = now_s() - t0;
    std::printf("GATED wall_s=%.1f virtual_ms=%lld max_skew_ms=%.2f\n", wall, (long long)(D / 1000000),
                max_skew / 1e6);
    std::fflush(stdout);
    for (auto& g : qs) {
        std::string txt = slurp(g.console);
        std::vector<std::string> lines;
        for (auto& l : wbu::split_lines(txt)) {
            if (l.find("SQL rows=") != std::string::npos || l.find("SQL_ERR") != std::string::npos ||
                l.find("SQL_READY") != std::string::npos || l.find("COMPONENT_EXIT") != std::string::npos ||
                l.find("GUEST_START") != std::string::npos || l.find("COMPONENT_ERR") != std::string::npos)
                lines.push_back(l);
        }
        size_t start = lines.size() > 4 ? lines.size() - 4 : 0;
        for (size_t k = start; k < lines.size(); k++)
            std::printf("CONSOLE %s: %s\n", g.role.c_str(), lines[k].c_str());
    }
    std::string cli = slurp(qs[3].console);
    std::vector<std::string> rows;
    for (auto& l : wbu::split_lines(cli))
        if (l.find("SQL rows=") != std::string::npos) rows.push_back(l);
    int rc = 0;
    if (rows.empty()) {
        std::printf("GATED_RESULT FAIL no SQL result\n");
        rc = 1;
    } else {
        std::printf("GATED_RESULT PASS %s\n", rows.back().c_str());
    }
    for (auto& g : qs) {
        g.q.close_conn();
        g.sock.close_conn();
        if (g.pid > 0) {
            kill(g.pid, SIGKILL);
            int st = 0;
            waitpid(g.pid, &st, 0);
        }
    }
    for (int ls : listeners) close(ls);
    std::fflush(stdout);
    return rc;
}

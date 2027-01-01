// coord_qemu.cpp — lockstep coordinator for real QEMU guests (ported from
// cluster/scripts/coord_qemu.py). Owns the shared logical clock (virtual-ns
// event calendar) and the deterministic link model; each guest runs guestd as
// /init and is gated step-by-step with QMP stop/cont over a serial chardev.
#include "node.hpp"
#include "../../tools/wb_util.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netinet/in.h>
#include <queue>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

const double kTimeScale = 1.0;

double wall_s() {
    static auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

int connect_unix_retry(const std::string& path, double timeout_s, bool wait_for_accept) {
    auto start = std::chrono::steady_clock::now();
    while (true) {
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd, (struct sockaddr*)&addr, sizeof addr) == 0) {
            if (!wait_for_accept) {
                struct timeval tv;
                tv.tv_sec = 60;
                tv.tv_usec = 0;
                ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
            }
            return fd;
        }
        ::close(fd);
        double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeout_s) return -1;
        if (wait_for_accept) usleep(50000);
        else usleep(200000);
    }
}

bool send_all(int fd, const std::string& s) {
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
    bool simple(const std::string& name, Json& out) { return cmd(name, Json::null(), out); }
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
    std::string outdir;
    std::string ser_path, qmp_path;
    std::vector<std::string> sock_paths;
    std::string console;
    FILE* logf = nullptr;
    pid_t pid = -1;
    Serial serial;
    QMP qmp;
    std::vector<std::string> logs;
    size_t sent_logs = 0;
    bool closed = false;
};

bool cmd_simple(Guest& g, const std::string& name) {
    Json out;
    return g.qmp.simple(name, out);
}

std::string qmp_string_result(const Json& r) {
    const Json* v = r.get("return");
    if (!v) return "";
    if (v->is_str()) return v->str;
    return "";
}

void spawn_qemu(Guest& g, const std::string& qemu, const std::string& kernel, const std::string& initrd,
                bool vmstate) {
    char sp[128], qp[128];
    std::snprintf(sp, sizeof sp, "/tmp/wbc-%d-%d-ser.sock", (int)::getpid(), g.id);
    std::snprintf(qp, sizeof qp, "/tmp/wbc-%d-%d-qmp.sock", (int)::getpid(), g.id);
    g.ser_path = sp;
    g.qmp_path = qp;
    g.sock_paths = {g.ser_path, g.qmp_path};
    g.console = g.outdir + "/console_" + std::to_string(g.id) + ".log";
    for (auto& p : g.sock_paths) remove_file(p);
    std::vector<std::string> cmd = {
        qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
        "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
        "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
        "-kernel", kernel, "-initrd", initrd,
        "-cpu", "qemu64,-rdrand,-rdseed",
        "-icount", "shift=10,sleep=off,align=off",
        "-append", "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog",
        "-serial", "file:" + g.console,
        "-chardev", "socket,id=hs" + std::to_string(g.id) + ",path=" + g.ser_path + ",server=on,wait=off",
        "-serial", "chardev:hs" + std::to_string(g.id),
        "-qmp", "unix:" + g.qmp_path + ",server=on,wait=off"};
    if (vmstate) {
        std::string disk = g.outdir + "/vmstate_" + std::to_string(g.id) + ".qcow2";
        std::string qimg = which("qemu-img");
        if (qimg.empty()) qimg = join_path(dir_name(qemu), "qemu-img");
        std::string out;
        std::vector<std::string> qc = {qimg, "create", "-f", "qcow2", disk, "64M"};
        run_capture(qc, out);
        cmd.push_back("-drive");
        cmd.push_back("file=" + disk + ",if=none,id=vmstate" + std::to_string(g.id) + ",format=qcow2");
        cmd.push_back("-device");
        cmd.push_back("ide-hd,drive=vmstate" + std::to_string(g.id));
    }
    std::string errpath = g.outdir + "/qemu_" + std::to_string(g.id) + ".stderr";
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

bool guest_open(Guest& g) {
    if (!g.qmp.open(g.qmp_path)) return false;
    if (!g.serial.open(g.ser_path)) return false;
    return true;
}

bool guest_hello(Guest& g) {
    Json h;
    if (!g.serial.recv(h)) return false;
    if (h.at("type").str_or("") != "hello") return false;
    return cmd_simple(g, "stop");
}

bool guest_step(Guest& g, const Json& cmd, Json& out) {
    if (!cmd_simple(g, "cont")) return false;
    if (!g.serial.send(cmd)) return false;
    while (true) {
        if (!g.serial.recv(out)) return false;
        if (out.at("type").str_or("") == "out") break;
    }
    if (!cmd_simple(g, "stop")) return false;
    const Json* logs = out.get("logs");
    if (logs && logs->is_arr()) {
        for (const auto& l : logs->arr) g.logs.push_back(l.str);
    }
    return true;
}

Json guest_finish(Guest& g, i64 end_ns, const std::string& command, bool& ok) {
    Json none;
    ok = false;
    if (!cmd_simple(g, "cont")) return none;
    Json cmd = Json::object();
    cmd.set("cmd", Json::string(command));
    cmd.set("at", Json::integer(end_ns));
    if (!g.serial.send(cmd)) return none;
    Json out;
    while (true) {
        if (!g.serial.recv(out)) return none;
        if (out.at("type").str_or("") == "out") break;
    }
    const Json* logs = out.get("logs");
    if (logs && logs->is_arr()) {
        for (const auto& l : logs->arr) g.logs.push_back(l.str);
    }
    Json h;
    while (true) {
        if (!g.serial.recv(h)) return none;
        if (h.at("type").str_or("") == "hash") break;
    }
    cmd_simple(g, "stop");
    ok = true;
    return h;
}

bool guest_savevm(Guest& g, const std::string& tag) {
    Json args = Json::object();
    args.set("command-line", Json::string("savevm " + tag));
    Json r;
    if (!g.qmp.cmd("human-monitor-command", args, r)) return false;
    std::string out = qmp_string_result(r);
    if (contains(out, "Error") || contains(out, "error")) {
        std::fprintf(stderr, "savevm failed: %s\n", out.c_str());
        return false;
    }
    return true;
}

bool guest_loadvm(Guest& g, const std::string& tag) {
    Json args = Json::object();
    args.set("command-line", Json::string("loadvm " + tag));
    Json r;
    if (!g.qmp.cmd("human-monitor-command", args, r)) return false;
    std::string out = qmp_string_result(r);
    if (contains(out, "Error") || contains(out, "error")) {
        std::fprintf(stderr, "loadvm failed: %s\n", out.c_str());
        return false;
    }
    return true;
}

void guest_close(Guest& g) {
    if (g.closed) return;
    g.closed = true;
    g.serial.close();
    g.qmp.close();
    if (g.pid > 0) {
        ::kill(g.pid, SIGTERM);
        for (int i = 0; i < 50; i++) {
            int st = 0;
            pid_t r = ::waitpid(g.pid, &st, WNOHANG);
            if (r == g.pid) break;
            usleep(100000);
        }
        ::kill(g.pid, SIGKILL);
        int st = 0;
        ::waitpid(g.pid, &st, 0);
    }
    if (g.logf) std::fclose(g.logf);
    for (auto& p : g.sock_paths) remove_file(p);
}

struct Opts {
    int nodes = 1;
    u64 seed = 7;
    i64 end_ms = 20;
    std::string out = "out/qemu";
    std::string kernel;
    std::string initrd;
    std::string qemu;
    int fault_node = -1;
    int fault_pct = 100;
    i64 fault_from_ms = 0;
    i64 fault_to_ms = 0;
    int snapshot_step = -1;
    bool have_fault = false;
};

// Event heap
struct Ev {
    i64 at;
    u64 tie;
    int kind;  // 0 timer 1 msg
    int dst;
    Json msg;
};
struct EvCmp {
    bool operator()(const Ev& a, const Ev& b) const {
        if (a.at != b.at) return a.at > b.at;
        return a.tie > b.tie;
    }
};

struct FaultPlan {
    bool on = false;
    int node = -1;
    int pct = 100;
    i64 from = 0;
    i64 to = 0;
};

bool fault_drop(u64 seed, int src, int dst, u64 pkt, i64 at, const FaultPlan& f) {
    if (!f.on || src != f.node) return false;
    if (!(f.from <= at && at < f.to)) return false;
    u64 r = splitmix64(seed * 1000003ULL + (u64)src * 1009ULL + (u64)dst * 7919ULL + pkt + 0x51ed270bULL);
    return (int)(r % 100) < f.pct;
}

bool net_drop(u64 seed, int src, int dst, u64 pkt) {
    u64 r = splitmix64(seed * 1000003ULL + (u64)src * 1009ULL + (u64)dst * 7919ULL + pkt + 0x9e3779b97f4a7c15ULL);
    return r % 5 == 0;
}

Json make_step_cmd(i64 at, int kind, const Json* msg) {
    Json c = Json::object();
    c.set("cmd", Json::string("step"));
    c.set("at", Json::integer(at));
    c.set("kind", Json::string(kind == 0 ? "timer" : "msg"));
    if (kind == 1 && msg) c.set("msg", *msg);
    return c;
}

void write_traces(Guest& g, const Json& h, const std::string& arm, const std::string& outdir, bool& all_ok) {
    std::string text;
    for (auto& l : g.logs) {
        text += l;
        text.push_back('\n');
    }
    write_file(outdir + "/trace-node" + std::to_string(g.id) + ".txt", text);
    std::string local_fnv = hex64(fnv1a64(text));
    std::string fnv = h.at("fnv").str_or("");
    bool match = local_fnv == fnv;
    if (!match) all_ok = false;
    std::printf("NODE_HASH arm=%s node=%d events=%lld fnv1a=%s sha256=%s trace_rehash=%s match=%s\n",
                arm.c_str(), g.id, (long long)h.at("events").i64_or(0), fnv.c_str(),
                h.at("sha").str_or("").c_str(), local_fnv.c_str(), match ? "True" : "False");
    std::fflush(stdout);
}

int run(const Opts& o) {
    double t0 = wall_s();
    make_dirs(o.out);
    u64 seed = o.seed;
    int n = o.nodes;
    i64 end_ns = o.end_ms * 1000000;
    bool tt = o.snapshot_step >= 0;
    FaultPlan fault;
    if (o.fault_node >= 0) {
        fault.on = true;
        fault.node = o.fault_node;
        fault.pct = o.fault_pct;
        fault.from = o.fault_from_ms * 1000000;
        fault.to = o.fault_to_ms * 1000000;
    }
    std::vector<Guest> guests(n);
    for (int i = 0; i < n; i++) {
        guests[i].id = i;
        guests[i].outdir = o.out;
        spawn_qemu(guests[i], o.qemu, o.kernel, o.initrd, tt);
    }
    for (int i = 0; i < n; i++) {
        if (!guest_open(guests[i])) {
            std::fprintf(stderr, "guest open failed\n");
            return 1;
        }
    }
    for (int i = 0; i < n; i++) {
        if (!guest_hello(guests[i])) {
            std::fprintf(stderr, "guest hello failed\n");
            return 1;
        }
    }
    double boot_s = wall_s() - t0;

    std::priority_queue<Ev, std::vector<Ev>, EvCmp> heap;
    u64 tie = 0;
    int steps = 0, sent = 0, dropped = 0, delivered = 0;
    auto push = [&](i64 at, int kind, int dst, const Json& msg) {
        if (at >= end_ns) return;
        tie++;
        Ev e;
        e.at = at;
        e.tie = tie;
        e.kind = kind;
        e.dst = dst;
        e.msg = msg;
        heap.push(e);
    };
    auto emit = [&](i64 at, int src, const Json* wires, int& s_out, int& d_out) {
        s_out = 0;
        d_out = 0;
        if (!wires || !wires->is_arr()) return;
        for (const auto& w : wires->arr) {
            s_out++;
            const Json* m = w.get("msg");
            if (!m) continue;
            u64 pkt = (u64)m->at("pkt").i64_or(0);
            int mdst = (int)m->at("dst").i64_or(0);
            if (net_drop(seed, src, mdst, pkt) || fault_drop(seed, src, mdst, pkt, at, fault)) {
                d_out++;
                continue;
            }
            Json msg = Json::object();
            msg.set("src", Json::integer(m->at("src").i64_or(0)));
            msg.set("dst", Json::integer(mdst));
            msg.set("req_seq", Json::integer(m->at("req_seq").i64_or(0)));
            msg.set("pkt", Json::integer((i64)pkt));
            msg.set("kind", Json::string(m->at("kind").str_or("")));
            msg.set("payload", Json::integer(m->at("payload").i64_or(0)));
            push(at + w.at("delay_ns").i64_or(0), 1, mdst, msg);
        }
    };

    for (int i = 0; i < n; i++) {
        Json cmd = Json::object();
        cmd.set("cmd", Json::string("init"));
        cmd.set("seed", Json::integer((i64)seed));
        cmd.set("id", Json::integer(i));
        cmd.set("n", Json::integer(n));
        cmd.set("end", Json::integer(end_ns));
        Json out;
        if (!guest_step(guests[i], cmd, out)) {
            std::fprintf(stderr, "guest init failed\n");
            return 1;
        }
        steps++;
        if (out.at("timer_at").i64_or(0) != 0) push(out.at("timer_at").i64_or(0), 0, i, Json::null());
        int s_, d_;
        emit(0, i, out.get("wires"), s_, d_);
        sent += s_;
        dropped += d_;
    }

    struct Snap {
        std::vector<Ev> heap;
        u64 tie = 0;
        int steps = 0, sent = 0, dropped = 0, delivered = 0;
        std::vector<int> loglens;
    };
    Snap snapshot;
    bool have_snap = false;

    auto capture = [&]() {
        for (auto& g : guests) guest_savevm(g, "cp1");
        snapshot.heap.clear();
        auto h = heap;
        while (!h.empty()) {
            snapshot.heap.push_back(h.top());
            h.pop();
        }
        snapshot.tie = tie;
        snapshot.steps = steps;
        snapshot.sent = sent;
        snapshot.dropped = dropped;
        snapshot.delivered = delivered;
        snapshot.loglens.clear();
        for (auto& g : guests) snapshot.loglens.push_back((int)g.logs.size());
        have_snap = true;
    };

    auto drain = [&](int snapshot_at) {
        while (!heap.empty()) {
            Ev e = heap.top();
            heap.pop();
            if (e.at >= end_ns) break;
            Json cmd = make_step_cmd(e.at, e.kind, e.kind == 1 ? &e.msg : nullptr);
            Json out;
            if (!guest_step(guests[e.dst], cmd, out)) {
                std::fprintf(stderr, "guest step failed\n");
                std::exit(1);
            }
            steps++;
            if (e.kind == 1) delivered++;
            if (!out.at("done").bool_or(false)) {
                if (out.at("timer_at").i64_or(0) != 0) push(out.at("timer_at").i64_or(0), 0, e.dst, Json::null());
                int s_, d_;
                emit(e.at, e.dst, out.get("wires"), s_, d_);
                sent += s_;
                dropped += d_;
            }
            if (snapshot_at >= 0 && !have_snap && steps == snapshot_at) capture();
        }
    };

    if (tt && !have_snap && steps == o.snapshot_step) capture();
    drain(tt ? o.snapshot_step : -1);

    auto finish_all = [&](std::vector<Json>& hs, bool& ok) {
        ok = true;
        for (int i = 0; i < n; i++) {
            bool gok = false;
            Json h = guest_finish(guests[i], end_ns, "finish", gok);
            if (!gok) return false;
            hs.push_back(h);
        }
        return true;
    };

    bool tt_ok = true;
    if (tt) {
        if (!have_snap) {
            std::printf("TIME_TRAVEL_FAIL snapshot step %d not reached (steps=%d)\n", o.snapshot_step, steps);
            return 1;
        }
        std::vector<Json> hashes_a;
        bool ok = false;
        if (!finish_all(hashes_a, ok)) return 1;
        std::vector<std::vector<std::string>> logs_a;
        for (auto& g : guests) logs_a.push_back(g.logs);
        for (auto& g : guests) guest_loadvm(g, "cp1");
        for (int i = 0; i < n; i++) {
            int keep = snapshot.loglens[i];
            if ((int)guests[i].logs.size() > keep) guests[i].logs.resize(keep);
        }
        heap = std::priority_queue<Ev, std::vector<Ev>, EvCmp>();
        for (const auto& e : snapshot.heap) heap.push(e);
        tie = snapshot.tie;
        steps = snapshot.steps;
        sent = snapshot.sent;
        dropped = snapshot.dropped;
        delivered = snapshot.delivered;
        drain(-1);
        std::vector<Json> hashes_b;
        if (!finish_all(hashes_b, ok)) return 1;
        std::vector<std::vector<std::string>> logs_b;
        for (auto& g : guests) logs_b.push_back(g.logs);
        for (int i = 0; i < n; i++) {
            bool same = hashes_a[i].at("fnv").str_or("") == hashes_b[i].at("fnv").str_or("") &&
                        hashes_a[i].at("sha").str_or("") == hashes_b[i].at("sha").str_or("") &&
                        logs_a[i] == logs_b[i];
            tt_ok = tt_ok && same;
            std::printf("TIME_TRAVEL node=%d branchA=%s branchB=%s events=%lld match=%s\n", i,
                        hashes_a[i].at("fnv").str_or("").c_str(), hashes_b[i].at("fnv").str_or("").c_str(),
                        (long long)hashes_a[i].at("events").i64_or(0), same ? "YES" : "NO");
        }
        bool all_ok = true;
        for (int i = 0; i < n; i++) write_traces(guests[i], hashes_b[i], "qemu", o.out, all_ok);
        std::printf("TIME_TRAVEL_RESULT %s snapshot_step=%d wall_s=%.2f\n", tt_ok ? "PASS" : "FAIL",
                    o.snapshot_step, wall_s() - t0);
    } else {
        std::vector<Json> hs;
        bool all_ok = true;
        for (int i = 0; i < n; i++) {
            bool ok = false;
            Json h = guest_finish(guests[i], end_ns, "stop", ok);
            if (!ok) return 1;
            hs.push_back(h);
        }
        for (int i = 0; i < n; i++) write_traces(guests[i], hs[i], "qemu", o.out, all_ok);
    }
    double wall = wall_s() - t0;
    std::printf("COORD_QEMU seed=%llu nodes=%d end_ns=%lld steps=%d sent=%d delivered=%d dropped=%d boot_s=%.2f wall_s=%.2f\n",
                (unsigned long long)seed, n, (long long)end_ns, steps, sent, delivered, dropped, boot_s, wall);
    std::fflush(stdout);
    for (auto& g : guests) guest_close(g);
    if (tt && !tt_ok) return 1;
    (void)kTimeScale;
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    Opts o;
    std::string root = dir_name(exe_dir());  // cluster/ from cluster/bin/coord_qemu
    const char* wbk = std::getenv("WB_KERNEL");
    o.kernel = wbk && *wbk ? wbk : (root + "/.cache/vmlinuz-virt");
    o.initrd = root + "/out/qemu_initrd.cpio.gz";
    o.qemu = which("qemu-system-x86_64");
    if (o.qemu.empty()) o.qemu = "/opt/homebrew/bin/qemu-system-x86_64";
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--nodes") o.nodes = std::atoi(val().c_str());
        else if (a == "--seed") o.seed = std::strtoull(val().c_str(), nullptr, 10);
        else if (a == "--end-ms") o.end_ms = std::atoll(val().c_str());
        else if (a == "--out") o.out = val();
        else if (a == "--kernel") o.kernel = val();
        else if (a == "--initrd") o.initrd = val();
        else if (a == "--qemu") o.qemu = val();
        else if (a == "--fault-node") o.fault_node = std::atoi(val().c_str());
        else if (a == "--fault-pct") o.fault_pct = std::atoi(val().c_str());
        else if (a == "--fault-from-ms") o.fault_from_ms = std::atoll(val().c_str());
        else if (a == "--fault-to-ms") o.fault_to_ms = std::atoll(val().c_str());
        else if (a == "--snapshot-step") o.snapshot_step = std::atoi(val().c_str());
    }
    return run(o);
}

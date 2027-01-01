// guestd.cpp — /init workload for the QEMU arm (ported from Go cmd/guestd).
// Same deterministic node state machine as node.hpp; timestamps come from the
// shared logical clock supplied by the coordinator over /dev/ttyS1 (a QEMU
// chardev socket). Spins on the guest's icount-backed CLOCK_MONOTONIC until
// the shared deadline is reached before executing each step.
#include "node.hpp"
#include "../../tools/wb_util.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

using namespace node;
using namespace wbu;

namespace {

#if defined(__x86_64__) && defined(__linux__)
static long raw_syscall3(long nr, long a1, long a2, long a3) {
    long ret;
    register long r10 __asm__("r10") = 0;
    (void)r10;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "memory");
    return ret;
}
static long raw_syscall5(long nr, long a1, long a2, long a3, long a4, long a5) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return ret;
}
static void sys_mount(const char* src, const char* tgt, const char* fs) {
    raw_syscall5(165, (long)src, (long)tgt, (long)fs, 0, 0);
}
static void sys_reboot_poweroff() {
    raw_syscall3(169, 0xfee1dead, 672274793, 0x4321fedc);
    raw_syscall3(169, 0xfee1dead, 672274793, 0x01234567);
}
#else
static void sys_mount(const char*, const char*, const char*) {}
static void sys_reboot_poweroff() {}
#endif

i64 clockNow() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (i64)ts.tv_nsec + (i64)ts.tv_sec * 1000000000LL;
}

void poweroff() {
    sys_reboot_poweroff();
    while (true) pause();
}

Json msg_json(const Msg& m) {
    Json j = Json::object();
    j.set("src", Json::integer(m.src));
    j.set("dst", Json::integer(m.dst));
    j.set("req_seq", Json::integer((i64)m.req_seq));
    j.set("pkt", Json::integer((i64)m.pkt));
    j.set("kind", Json::string(m.kind));
    j.set("payload", Json::integer((i64)m.payload));
    return j;
}

Msg parse_msg(const Json& j) {
    Msg m;
    m.src = (int)j.at("src").i64_or(0);
    m.dst = (int)j.at("dst").i64_or(0);
    m.req_seq = (u64)j.at("req_seq").i64_or(0);
    m.pkt = (u64)j.at("pkt").i64_or(0);
    m.kind = j.at("kind").str_or("");
    m.payload = (u64)j.at("payload").i64_or(0);
    return m;
}

Json wires_json(const StepOut& out) {
    Json arr = Json::array();
    for (const auto& w : out.wires) {
        Json wj = Json::object();
        wj.set("dst", Json::integer(w.dst));
        wj.set("pkt", Json::integer((i64)w.pkt));
        wj.set("delay_ns", Json::integer(w.delay_ns));
        wj.set("msg", msg_json(w.msg));
        arr.push(wj);
    }
    return arr;
}

void send_line(int fd, const Json& j) {
    std::string s = j.dump();
    s.push_back('\n');
    size_t off = 0;
    while (off < s.size()) {
        ssize_t w = ::write(fd, s.data() + off, s.size() - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
}

Json out_msg(const char* type, i64 at, const StepOut& out, const std::vector<std::string>& logs,
             i64 vct, bool with_wires, bool with_done) {
    Json j = Json::object();
    j.set("type", Json::string(type));
    j.set("at", Json::integer(at));
    if (with_wires) {
        Json w = wires_json(out);
        if (!w.arr.empty()) j.set("wires", w);
        if (out.timer_at) j.set("timer_at", Json::integer(out.timer_at));
    }
    if (with_done && out.done) j.set("done", Json::boolean(true));
    if (!logs.empty()) {
        Json la = Json::array();
        for (auto& l : logs) la.push(Json::string(l));
        j.set("logs", la);
    }
    if (vct) j.set("vct", Json::integer(vct));
    return j;
}

}  // namespace

int main() {
    ::mkdir("/proc", 0555);
    ::mkdir("/sys", 0555);
    ::mkdir("/dev", 0755);
    sys_mount("proc", "/proc", "proc");
    sys_mount("sysfs", "/sys", "sysfs");
    sys_mount("devtmpfs", "/dev", "devtmpfs");

    int fd = ::open("/dev/ttyS1", O_RDWR);
    if (fd < 0) {
        std::printf("GUEST_ERR ttyS1\n");
        poweroff();
    }
    {
        Json hello = Json::object();
        hello.set("type", Json::string("hello"));
        hello.set("id", Json::integer(-1));
        send_line(fd, hello);
    }
    std::string buf;
    Node* nd = nullptr;
    i64 base = 0;
    size_t sentLogs = 0;
    char rbuf[65536];
    while (true) {
        // pull one line
        std::string line;
        while (true) {
            auto nl = buf.find('\n');
            if (nl != std::string::npos) {
                line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                break;
            }
            ssize_t r = ::read(fd, rbuf, sizeof rbuf);
            if (r <= 0) goto done;
            buf.append(rbuf, (size_t)r);
        }
        line = trim(line);
        if (line.empty()) continue;
        {
            Json c;
            if (!json_parse(line, c)) continue;
            std::string cmd = c.at("cmd").str_or("");
            if (cmd == "init") {
                base = clockNow();
                delete nd;
                nd = new Node(Config{(u64)c.at("seed").i64_or(0), (int)c.at("id").i64_or(0),
                                     (int)c.at("n").i64_or(0), c.at("end").i64_or(0)});
                StepIn in;
                in.at = 0;
                in.kind = KindInit;
                StepOut out = nd->Step(in);
                sentLogs = nd->trace.lines.size();
                std::vector<std::string> logs(nd->trace.lines.begin(), nd->trace.lines.end());
                Json m = out_msg("out", 0, out, logs, clockNow() - base, true, false);
                send_line(fd, m);
            } else if (cmd == "step") {
                i64 at = c.at("at").i64_or(0);
                while (clockNow() - base < at) {
                }
                StepIn in;
                in.at = at;
                in.kind = c.at("kind").str_or("");
                const Json* mj = c.get("msg");
                if (mj && mj->is_obj()) {
                    in.msg = parse_msg(*mj);
                    in.has_msg = true;
                }
                StepOut out = nd->Step(in);
                std::vector<std::string> logs(nd->trace.lines.begin() + (long)sentLogs, nd->trace.lines.end());
                sentLogs = nd->trace.lines.size();
                Json m = out_msg("out", at, out, logs, clockNow() - base, true, true);
                send_line(fd, m);
            } else if (cmd == "stop" || cmd == "finish") {
                if (nd) {
                    i64 at = c.at("at").i64_or(0);
                    StepIn in;
                    in.at = at;
                    in.kind = KindStop;
                    StepOut out = nd->Step(in);
                    std::vector<std::string> logs(nd->trace.lines.begin() + (long)sentLogs, nd->trace.lines.end());
                    sentLogs = nd->trace.lines.size();
                    Json m = out_msg("out", at, out, logs, clockNow() - base, false, true);
                    send_line(fd, m);
                    Json h = Json::object();
                    h.set("type", Json::string("hash"));
                    h.set("events", Json::integer((i64)nd->trace.lines.size()));
                    h.set("fnv", Json::string(fmt16(nd->trace.FNV())));
                    h.set("sha", Json::string(nd->trace.SHA256()));
                    send_line(fd, h);
                }
                if (cmd == "stop") poweroff();
            }
        }
    }
done:
    poweroff();
    return 0;
}

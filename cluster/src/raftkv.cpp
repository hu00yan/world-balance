// raftkv.cpp — replicated KV cluster run as /init in QEMU (ported from the Go
// cluster/raft main.go, which drove hashicorp/raft). A small Raft implementation
// over TCP keeps the same log-index/term structure and therefore the same FSM
// hashes (cmd_hash / log_hash / state_hash) for the demo and the crash arm.
#include "../../tools/wb_util.hpp"

#include <arpa/inet.h>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <fcntl.h>
#include <poll.h>
#include <errno.h>
#include <sched.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <time.h>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

std::mutex g_mu;
std::condition_variable g_cv;

i64 clockNow() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (i64)ts.tv_nsec + (i64)ts.tv_sec * 1000000000LL;
}

const i64 SEC = 1000000000LL;
const i64 MS = 1000000LL;

u64 fnvAdd(u64 h, const std::string& s) {
    for (unsigned char c : s) {
        h ^= c;
        h *= 0x100000001b3ULL;
    }
    h ^= '\n';
    h *= 0x100000001b3ULL;
    return h;
}

std::string stateHash(const std::map<std::string, std::string>& store) {
    u64 h = 0xcbf29ce484222325ULL;
    for (auto& kv : store) h = fnvAdd(h, kv.first + "=" + kv.second);
    return hex64(h);
}

struct FSM {
    std::map<std::string, std::string> store;
    int applied = 0;
    int setCount = 0;
    u64 cmdHash = 0xcbf29ce484222325ULL;
    u64 logHash = 0xcbf29ce484222325ULL;
    std::vector<std::string> logs;
    int id = 0;
    int nops = 0;
    bool printed = false;
    bool resultPrinted = false;

    void apply(int64_t index, int64_t term, const std::string& data) {
        std::string cmd = trim(data);
        auto fields = split_ws(cmd);
        if (fields.size() == 3 && fields[0] == "set") {
            store[fields[1]] = fields[2];
            setCount++;
            std::string recCmd = std::to_string(index) + "|" + cmd;
            std::string recLog = std::to_string(index) + "|" + std::to_string(term) + "|" + cmd;
            cmdHash = fnvAdd(cmdHash, recCmd);
            logHash = fnvAdd(logHash, recLog);
            logs.push_back(recLog);
            std::printf("TRACE vt=%lld event=APPLY idx=%lld term=%lld cmd=\"%s\"\n", (long long)clockNow(),
                        (long long)index, (long long)term, cmd.c_str());
            std::fflush(stdout);
            if (setCount == nops && !printed) {
                printed = true;
                std::printf("RAFT_RESULT id=%d n=%d sets=%d applied=%d cmd_hash=%016llx log_hash=%016llx state_hash=%s\n",
                            id, nops, setCount, applied + 1, (unsigned long long)cmdHash,
                            (unsigned long long)logHash, stateHash(store).c_str());
                std::fflush(stdout);
                resultPrinted = true;
            }
        }
        applied++;
    }
};

struct Entry {
    i64 index = 0;
    i64 term = 0;
    std::string data;
};

struct Raft {
    int id = 0;
    int nodes = 2;
    int port = 9000;
    std::vector<std::string> peerAddrs;
    FSM* fsm = nullptr;
    std::mutex mu;
    std::condition_variable cv;

    i64 currentTerm = 1;
    std::string votedFor;
    std::vector<Entry> log;  // 1-based: log[i-1].index == i
    i64 commitIndex = 0;
    i64 lastApplied = 0;
    int role = 0;  // 0 follower 1 candidate 2 leader
    int leaderId = -1;
    std::vector<i64> nextIndex, matchIndex;
    std::map<int, bool> voteGranted;
    bool stopped = false;
    bool synced = false;
    int lfd = -1;

    i64 lastContactNs = 0;
    i64 electionTimeoutNs = 0;

    void initTimeouts() {
        // deterministic per-node election timeout: 300ms + id*120ms
        electionTimeoutNs = (300 + id * 120) * MS;
        lastContactNs = clockNow();
    }

    i64 lastIndex() const { return (i64)log.size(); }
    i64 lastTerm() const { return log.empty() ? 0 : log.back().term; }
    i64 termAt(i64 idx) const { return (idx >= 1 && idx <= (i64)log.size()) ? log[idx - 1].term : 0; }

    // network: length-prefixed JSON over TCP
    static bool sendFrame(int fd, const std::string& s) {
        std::string b;
        uint32_t n = (uint32_t)s.size();
        b.push_back((char)(n >> 24));
        b.push_back((char)(n >> 16));
        b.push_back((char)(n >> 8));
        b.push_back((char)n);
        b += s;
        size_t off = 0;
        while (off < b.size()) {
            ssize_t w = ::send(fd, b.data() + off, b.size() - off, 0);
            if (w <= 0) return false;
            off += (size_t)w;
        }
        return true;
    }
    static bool recvFrame(int fd, std::string& out) {
        unsigned char hdr[4];
        size_t got = 0;
        while (got < 4) {
            ssize_t r = ::recv(fd, hdr + got, 4 - got, 0);
            if (r <= 0) return false;
            got += (size_t)r;
        }
        uint32_t n = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
        if (n > (16u << 20)) return false;
        out.assign(n, '\0');
        size_t off = 0;
        while (off < n) {
            ssize_t r = ::recv(fd, &out[off], n - off, 0);
            if (r <= 0) return false;
            off += (size_t)r;
        }
        return true;
    }

    // Process one incoming RPC message; returns response JSON.
    std::string handleRPC(const Json& req) {
        std::lock_guard<std::mutex> lk(mu);
        std::string type = req.at("type").str_or("");
        i64 term = req.at("term").i64_or(0);
        Json resp = Json::object();
        if (type == "vote") {
            if (term > currentTerm && !stopped) {
                currentTerm = term;
                votedFor = "";
                role = 0;
                leaderId = -1;
            }
            bool grant = false;
            if (term == currentTerm && (votedFor.empty() || votedFor == std::to_string(req.at("cand").i64_or(-1))) &&
                !stopped) {
                i64 candLastIdx = req.at("last_idx").i64_or(0);
                i64 candLastTerm = req.at("last_term").i64_or(0);
                if (candLastTerm > lastTerm() || (candLastTerm == lastTerm() && candLastIdx >= lastIndex())) {
                    grant = true;
                    votedFor = std::to_string(req.at("cand").i64_or(-1));
                    lastContactNs = clockNow();
                }
            }
            resp.set("type", Json::string("vote_resp"));
            resp.set("term", Json::integer(currentTerm));
            resp.set("grant", Json::boolean(grant));
            return resp.dump();
        }
        if (type == "append") {
            if (term < currentTerm || stopped) {
                resp.set("type", Json::string("append_resp"));
                resp.set("term", Json::integer(currentTerm));
                resp.set("success", Json::boolean(false));
                resp.set("match", Json::integer(0));
                return resp.dump();
            }
            if (term > currentTerm) {
                currentTerm = term;
                votedFor = "";
            }
            role = 0;
            leaderId = (int)req.at("leader").i64_or(-1);
            lastContactNs = clockNow();
            i64 prevIdx = req.at("prev_idx").i64_or(0);
            i64 prevTerm = req.at("prev_term").i64_or(0);
            bool ok = true;
            if (prevIdx > lastIndex()) ok = false;
            else if (prevIdx > 0 && termAt(prevIdx) != prevTerm) ok = false;
            i64 match = 0;
            if (ok) {
                i64 idx = prevIdx;
                const Json* entries = req.get("entries");
                if (entries && entries->is_arr()) {
                    for (const auto& e : entries->arr) {
                        i64 ei = e.at("index").i64_or(0);
                        i64 et = e.at("term").i64_or(0);
                        std::string ed = e.at("data").str_or("");
                        if (ei <= lastIndex()) {
                            if (termAt(ei) != et) {
                                log.resize((size_t)(ei - 1));
                                log.push_back(Entry{ei, et, ed});
                            }
                        } else {
                            log.push_back(Entry{ei, et, ed});
                        }
                        idx = ei;
                    }
                }
                match = idx;
                i64 lc = req.at("leader_commit").i64_or(0);
                if (lc > commitIndex) {
                    commitIndex = std::min(lc, lastIndex());
                    applyCommittedLocked();
                }
            }
            resp.set("type", Json::string("append_resp"));
            resp.set("term", Json::integer(currentTerm));
            resp.set("success", Json::boolean(ok));
            resp.set("match", Json::integer(match));
            return resp.dump();
        }
        resp.set("type", Json::string("nop"));
        return resp.dump();
    }

    void applyCommittedLocked() {
        while (lastApplied < commitIndex) {
            lastApplied++;
            const Entry& e = log[(size_t)(lastApplied - 1)];
            fsm->apply(e.index, e.term, e.data);
        }
        cv.notify_all();
    }

    bool sendRPC(int peer, const Json& req, Json& resp) {
        int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return false;
        struct timeval tv;
        tv.tv_sec = 1;
        tv.tv_usec = 0;
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        ::setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        std::string host = peerAddrs[peer];
        auto colon = host.find(':');
        std::string ip = host.substr(0, colon);
        int p = std::atoi(host.substr(colon + 1).c_str());
        struct sockaddr_in sa;
        std::memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons((uint16_t)p);
        ::inet_pton(AF_INET, ip.c_str(), &sa.sin_addr);
        {
            int fl = ::fcntl(fd, F_GETFL, 0);
            ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
            int cr = ::connect(fd, (struct sockaddr*)&sa, sizeof sa);
            if (cr != 0 && errno == EINPROGRESS) {
                struct pollfd pfd;
                pfd.fd = fd;
                pfd.events = POLLOUT;
                int pr = ::poll(&pfd, 1, 100);
                if (pr <= 0) {
                    ::close(fd);
                    return false;
                }
                int soerr = 0;
                socklen_t sl = sizeof soerr;
                ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &sl);
                if (soerr != 0) {
                    ::close(fd);
                    return false;
                }
            } else if (cr != 0) {
                ::close(fd);
                return false;
            }
            ::fcntl(fd, F_SETFL, fl);
        }
        bool ok = sendFrame(fd, req.dump());
        std::string line;
        if (ok) ok = recvFrame(fd, line);
        ::close(fd);
        if (!ok) return false;
        return json_parse(line, resp);
    }

    void startServer() {
        lfd = ::socket(AF_INET, SOCK_STREAM, 0);
        int one = 1;
        ::setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in sa;
        std::memset(&sa, 0, sizeof sa);
        sa.sin_family = AF_INET;
        sa.sin_port = htons((uint16_t)port);
        sa.sin_addr.s_addr = INADDR_ANY;
        ::bind(lfd, (struct sockaddr*)&sa, sizeof sa);
        ::listen(lfd, 16);
        std::thread([this]() {
            while (!stopped) {
                int c = ::accept(lfd, nullptr, nullptr);
                if (c < 0) {
                    if (stopped) break;
                    usleep(1000);
                    continue;
                }
                std::thread([this, c]() {
                    std::string line;
                    if (recvFrame(c, line)) {
                        Json req;
                        if (json_parse(line, req)) {
                            std::string resp = handleRPC(req);
                            sendFrame(c, resp);
                        }
                    }
                    ::close(c);
                }).detach();
            }
        }).detach();
    }

    void startElection() {
        std::unique_lock<std::mutex> lk(mu);
        currentTerm++;
        role = 1;
        votedFor = std::to_string(id);
        lastContactNs = clockNow();
        i64 term = currentTerm;
        i64 lidx = lastIndex(), lterm = lastTerm();
        lk.unlock();
        auto votes = std::make_shared<int>(1);
        auto vm = std::make_shared<std::mutex>();
        for (int p = 0; p < nodes; p++) {
            if (p == id) continue;
            std::thread([this, p, term, lidx, lterm, votes, vm]() {
                Json req = Json::object();
                req.set("type", Json::string("vote"));
                req.set("term", Json::integer(term));
                req.set("cand", Json::integer(id));
                req.set("last_idx", Json::integer(lidx));
                req.set("last_term", Json::integer(lterm));
                Json resp;
                if (!sendRPC(p, req, resp)) return;
                if (resp.at("grant").bool_or(false)) {
                    std::lock_guard<std::mutex> g(*vm);
                    (*votes)++;
                }
                std::lock_guard<std::mutex> lk2(mu);
                if (resp.at("term").i64_or(0) > currentTerm) {
                    currentTerm = resp.at("term").i64_or(0);
                    role = 0;
                }
                cv.notify_all();
            }).detach();
        }
        // wait for majority or higher-term abort (bounded)
        for (int i = 0; i < 15; i++) {
            usleep(10000);
            int v;
            {
                std::lock_guard<std::mutex> g(*vm);
                v = *votes;
            }
            std::lock_guard<std::mutex> g(mu);
            if (stopped) return;
            if (role != 1 || currentTerm != term) return;
            if (v >= nodes / 2 + 1) {
                role = 2;
                leaderId = id;
                nextIndex.assign(nodes, lastIndex() + 1);
                matchIndex.assign(nodes, 0);
                matchIndex[id] = lastIndex();
                // append noop entry for the new term
                log.push_back(Entry{lastIndex() + 1, currentTerm, ""});
                nextIndex[id] = lastIndex() + 1;
                matchIndex[id] = lastIndex();
                cv.notify_all();
                return;
            }
        }
    }

    void replicateOnce() {
        std::unique_lock<std::mutex> lk(mu);
        if (role != 2 || stopped) return;
        i64 term = currentTerm;
        for (int p = 0; p < nodes; p++) {
            if (p == id) continue;
            i64 ni = nextIndex[p];
            if (ni < 1) ni = 1;
            i64 prevIdx = ni - 1;
            i64 prevTerm = termAt(prevIdx);
            Json entries = Json::array();
            for (i64 idx = ni; idx <= lastIndex(); idx++) {
                const Entry& e = log[(size_t)(idx - 1)];
                Json ej = Json::object();
                ej.set("index", Json::integer(e.index));
                ej.set("term", Json::integer(e.term));
                ej.set("data", Json::string(e.data));
                entries.push(ej);
            }
            i64 lc = commitIndex;
            lk.unlock();
            Json req = Json::object();
            req.set("type", Json::string("append"));
            req.set("term", Json::integer(term));
            req.set("leader", Json::integer(id));
            req.set("prev_idx", Json::integer(prevIdx));
            req.set("prev_term", Json::integer(prevTerm));
            req.set("entries", entries);
            req.set("leader_commit", Json::integer(lc));
            Json resp;
            bool got = sendRPC(p, req, resp);
            lk.lock();
            if (stopped) return;
            if (role != 2 || currentTerm != term) return;
            if (got) {
                i64 rt = resp.at("term").i64_or(0);
                if (rt > currentTerm) {
                    currentTerm = rt;
                    role = 0;
                    return;
                }
                if (resp.at("success").bool_or(false)) {
                    i64 m = resp.at("match").i64_or(0);
                    if (m > matchIndex[p]) matchIndex[p] = m;
                    nextIndex[p] = std::max(nextIndex[p], m + 1);
                    // advance commit
                    std::vector<i64> ms;
                    for (int q = 0; q < nodes; q++) ms.push_back(q == id ? lastIndex() : matchIndex[q]);
                    std::sort(ms.begin(), ms.end());
                    i64 maj = ms[ms.size() / 2];
                    if (maj > commitIndex && termAt(maj) == currentTerm) {
                        commitIndex = maj;
                        applyCommittedLocked();
                    }
                } else {
                    if (nextIndex[p] > 1) nextIndex[p]--;
                }
            }
        }
    }

    bool appendCommand(const std::string& cmd, i64& outIdx) {
        std::lock_guard<std::mutex> lk(mu);
        if (role != 2) return false;
        i64 idx = lastIndex() + 1;
        log.push_back(Entry{idx, currentTerm, cmd});
        outIdx = idx;
        cv.notify_all();
        return true;
    }

    bool waitApplied(i64 idx, int timeout_ms) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        std::unique_lock<std::mutex> lk(mu);
        while (lastApplied < idx && !stopped) {
            if (cv.wait_until(lk, deadline) == std::cv_status::timeout) return false;
        }
        return lastApplied >= idx;
    }

    void shutdown() {
        std::lock_guard<std::mutex> lk(mu);
        stopped = true;
        cv.notify_all();
        if (lfd >= 0) ::close(lfd);
    }
};

void printAgentFree() {}

// raw syscalls (x86_64 Linux)
#if defined(__x86_64__)
long raw_syscall3(long nr, long a1, long a2, long a3) {
    long ret;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3) : "rcx", "r11", "memory");
    return ret;
}
long raw_syscall5(long nr, long a1, long a2, long a3, long a4, long a5) {
    long ret;
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    __asm__ volatile("syscall" : "=a"(ret) : "a"(nr), "D"(a1), "S"(a2), "d"(a3), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory");
    return ret;
}
#else
long raw_syscall3(long, long, long, long) { return -1; }
long raw_syscall5(long, long, long, long, long, long) { return -1; }
#endif

void setupNet(const std::string& ip) {
    int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) {
        std::printf("NET_ERR socket\n");
        return;
    }
    struct {
        char name[16];
        struct {
            unsigned short family;
            unsigned short port;
            unsigned char addr[4];
            unsigned char zero[8];
        } addr;
        unsigned char pad[8];
    } ifr;
    std::memset(&ifr, 0, sizeof ifr);
    std::strcpy(ifr.name, "eth0");
    int parts[4] = {0, 0, 0, 0};
    std::sscanf(ip.c_str(), "%d.%d.%d.%d", &parts[0], &parts[1], &parts[2], &parts[3]);
    ifr.addr.family = AF_INET;
    for (int i = 0; i < 4; i++) ifr.addr.addr[i] = (unsigned char)parts[i];
    ::ioctl(fd, 0x8916, &ifr);
    struct {
        char name[16];
        unsigned short flags;
        unsigned char pad[22];
    } iff;
    std::memset(&iff, 0, sizeof iff);
    std::strcpy(iff.name, "eth0");
    ::ioctl(fd, 0x8913, &iff);
    iff.flags |= 1;
    ::ioctl(fd, 0x8914, &iff);
    ::close(fd);
    std::printf("NET_READY ip=%s\n", ip.c_str());
    std::fflush(stdout);
}

void loadModules() {
    const char* dir = "/lib/modules/6.6.134-0-virt";
    const char* mods[] = {"failover", "net_failover", "virtio_net"};
    for (const char* m : mods) {
        std::string path = std::string(dir) + "/" + m + ".ko";
        int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) {
            std::printf("MODERR open %s\n", path.c_str());
            continue;
        }
        long e = raw_syscall3(313, fd, (long)"", 0);
        if (e != 0) std::printf("MODERR finit %s: %ld\n", path.c_str(), e);
        ::close(fd);
    }
}

void mountAll() {
    ::mkdir("/proc", 0555);
    ::mkdir("/sys", 0555);
    ::mkdir("/dev", 0755);
    raw_syscall5(165, (long)"proc", (long)"/proc", (long)"proc", 0, 0);
    raw_syscall5(165, (long)"sysfs", (long)"/sys", (long)"sysfs", 0, 0);
    raw_syscall5(165, (long)"devtmpfs", (long)"/dev", (long)"devtmpfs", 0, 0);
}

std::map<std::string, std::string> cmdline() {
    std::string b;
    read_file("/proc/cmdline", b);
    std::map<std::string, std::string> m;
    for (auto& f : split_ws(b)) {
        auto eq = f.find('=');
        if (eq != std::string::npos && eq > 0) m[f.substr(0, eq)] = f.substr(eq + 1);
    }
    return m;
}

void poweroff() {
    raw_syscall3(169, 0xfee1dead, 672274793, 0x4321fedc);
    raw_syscall3(169, 0xfee1dead, 672274793, 0x01234567);
    while (true) pause();
}

std::mutex g_faultMu;
std::condition_variable g_faultCv;
int g_faultDecision = -1;  // -1 none, 0 skip, 1 crash
bool g_govStop = false;

void governor(int id, FSM* fsm, Raft* raft, bool branch) {
    int fd = ::open("/dev/ttyS1", O_RDWR);
    if (fd < 0) {
        std::printf("GOV_ERR open ttyS1\n");
        return;
    }
    i64 base = clockNow();
    auto send = [&](const Json& j) {
        std::string s = j.dump() + "\n";
        size_t off = 0;
        while (off < s.size()) {
            ssize_t w = ::write(fd, s.data() + off, s.size() - off);
            if (w <= 0) break;
            off += (size_t)w;
        }
    };
    {
        Json hello = Json::object();
        hello.set("type", Json::string("hello"));
        hello.set("id", Json::integer(id));
        hello.set("base", Json::integer(base));
        send(hello);
    }
    std::string buf;
    char tmp[4096];
    while (true) {
        std::string line;
        while (true) {
            auto nl = buf.find('\n');
            if (nl != std::string::npos) {
                line = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                break;
            }
            ssize_t r = ::read(fd, tmp, sizeof tmp);
            if (r <= 0) return;
            buf.append(tmp, (size_t)r);
        }
        Json c;
        if (!json_parse(line, c)) continue;
        std::string cmd = c.at("cmd").str_or("");
        if (cmd == "fault") {
            const Json* cr = c.get("crash");
            if (cr) {
                std::lock_guard<std::mutex> lk(g_faultMu);
                g_faultDecision = cr->bool_or(false) ? 1 : 0;
                g_faultCv.notify_all();
            }
            continue;
        }
        if (cmd == "sync") {
            base = clockNow();
            {
                std::lock_guard<std::mutex> lk(raft->mu);
                if (!raft->synced) {
                    raft->synced = true;
                    raft->lastContactNs = clockNow();
                }
            }
            Json r = Json::object();
            r.set("type", Json::string("sync"));
            r.set("id", Json::integer(id));
            r.set("base", Json::integer(base));
            send(r);
            continue;
        }
        if (cmd != "runto") continue;
        i64 target = c.at("target").i64_or(0);
        while (clockNow() < target) {
            sched_yield();
        }
        Json r = Json::object();
        r.set("type", Json::string("done"));
        r.set("id", Json::integer(id));
        r.set("at", Json::integer(clockNow() - base));
        send(r);
    }
}

}  // namespace

int main() {
    setvbuf(stdout, nullptr, _IONBF, 0);
    mountAll();
    loadModules();
    auto cl = cmdline();
    std::string ip = trim(cl.count("ip") ? cl["ip"] : "");
    int id = cl.count("id") ? std::atoi(cl["id"].c_str()) : 0;
    int nodes = cl.count("nodes") ? std::atoi(cl["nodes"].c_str()) : 2;
    if (ip.empty()) ip = "10.0.0." + std::to_string(id + 1);
    u64 seed = cl.count("seed") ? std::strtoull(cl["seed"].c_str(), nullptr, 10) : 7;
    int nops = cl.count("n") ? std::atoi(cl["n"].c_str()) : 20;
    int faultK = cl.count("fault_k") ? std::atoi(cl["fault_k"].c_str()) : 0;
    bool branch = cl.count("branch") && cl["branch"] == "1";
    std::string port = cl.count("port") ? cl["port"] : "9000";
    setupNet(ip);
    std::string addr = ip + ":" + port;
    std::printf("RAFT_START id=%d nodes=%d seed=%llu n=%d ip=%s\n", id, nodes,
                (unsigned long long)seed, nops, ip.c_str());

    FSM fsm;
    fsm.id = id;
    fsm.nops = nops;
    Raft raft;
    raft.id = id;
    raft.nodes = nodes;
    raft.port = std::atoi(port.c_str());
    raft.fsm = &fsm;
    for (int i = 0; i < nodes; i++) raft.peerAddrs.push_back("10.0.0." + std::to_string(i + 1) + ":" + port);
    raft.nextIndex.assign(nodes, 1);
    raft.matchIndex.assign(nodes, 0);
    // BootstrapCluster: node 0 writes the initial configuration entry at index 1, term 1.
    if (id == 0) {
        raft.log.push_back(Entry{1, 1, ""});
        std::printf("BOOTSTRAP err=<nil>\n");
    }
    raft.initTimeouts();
    raft.startServer();
    // follower election timer
    std::thread([&raft]() {
        while (true) {
            usleep(10000);
            bool start = false;
            {
                std::lock_guard<std::mutex> lk(raft.mu);
                if (raft.stopped) return;
                if (!raft.synced) continue;
                if (raft.role != 2 && clockNow() - raft.lastContactNs > raft.electionTimeoutNs) {
                    start = true;
                }
            }
            if (start) raft.startElection();
        }
    }).detach();
    // leader replication timer
    std::thread([&raft]() {
        while (true) {
            usleep(15000);
            int role;
            {
                std::lock_guard<std::mutex> lk(raft.mu);
                if (raft.stopped) return;
                role = raft.role;
            }
            if (role == 2) raft.replicateOnce();
        }
    }).detach();
    std::printf("RAFT_READY id=%d\n", id);

    if (cl.count("gov") && cl["gov"] == "1") {
        std::thread(governor, id, &fsm, &raft, branch).detach();
    }

    std::thread([&]() {
        bool leaderPrinted = false;
        bool faultPrinted = false;
        while (true) {
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (fsm.setCount >= nops) return;
            }
            int role;
            {
                std::lock_guard<std::mutex> lk(raft.mu);
                role = raft.role;
            }
            if (role == 2) {
                if (!leaderPrinted) {
                    leaderPrinted = true;
                    std::printf("RAFT_LEADER id=%d vt=%lld\n", id, (long long)clockNow());
                }
                int i = -1;
                {
                    std::lock_guard<std::mutex> lk(raft.mu);
                    for (int k = 0; k < nops; k++) {
                        if (!fsm.store.count("k" + std::to_string(k))) {
                            i = k;
                            break;
                        }
                    }
                }
                if (i < 0) return;
                u64 val = splitmix64(seed * 1000003ULL + (u64)i);
                std::string cmd = "set k" + std::to_string(i) + " " + std::to_string(val);
                i64 idx = 0;
                if (!raft.appendCommand(cmd, idx)) {
                    usleep(20000);
                    continue;
                }
                bool applied = raft.waitApplied(idx, 5000);
                if (!applied) {
                    usleep(20000);
                    continue;
                }
                int s2;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    s2 = fsm.setCount;
                }
                if (faultK > 0 && !faultPrinted && id == 0 && s2 >= faultK) {
                    faultPrinted = true;
                    std::printf("FAULT_READY id=%d setCount=%d vt=%lld\n", id, s2, (long long)clockNow());
                    if (branch) {
                        std::unique_lock<std::mutex> lk(g_faultMu);
                        g_faultCv.wait(lk, [] { return g_faultDecision != -1; });
                        bool crash = g_faultDecision == 1;
                        lk.unlock();
                        if (!crash) {
                            std::printf("FAULT_SKIP id=%d\n", id);
                            continue;
                        }
                    }
                    raft.shutdown();
                    std::printf("FAULT_SHUTDOWN id=%d\n", id);
                    std::fflush(stdout);
                    while (true) usleep(1000000);
                }
                continue;
            }
            usleep(20000);
        }
    }).detach();

    // main: wait until this node has applied all nops set commands
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3000);
    while (true) {
        int sets, applied;
        u64 ch, lh;
        std::string sh;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            sets = fsm.setCount;
            applied = fsm.applied;
            ch = fsm.cmdHash;
            lh = fsm.logHash;
            sh = stateHash(fsm.store);
        }
        if (sets >= nops || std::chrono::steady_clock::now() > deadline) {
            std::printf("RAFT_RESULT id=%d n=%d sets=%d applied=%d cmd_hash=%016llx log_hash=%016llx state_hash=%s\n",
                        id, nops, sets, applied, (unsigned long long)ch, (unsigned long long)lh, sh.c_str());
            std::fflush(stdout);
            break;
        }
        usleep(20000);
    }
    usleep(10 * 1000000);
    raft.shutdown();
    if (cl.count("gov") && cl["gov"] == "1") {
        while (true) usleep(100000000);
    }
    poweroff();
    return 0;
}

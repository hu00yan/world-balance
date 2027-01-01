// multid.cpp — multi-node deterministic lockstep (ported from Go cmd/multid).
//   multid sim   --nodes N --seed S --end-ms MS [--out DIR] [fault flags]
//   multid coord --nodes N --seed S --end-ms MS --sock PATH
//   multid node  --id I --nodes N --seed S --end-ms MS --sock PATH [--out DIR]
#include "node.hpp"
#include "sim.hpp"
#include "../../tools/wb_util.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

struct LocalActor : sim::Actor {
    node::Node* n;
    explicit LocalActor(node::Node* nd) : n(nd) {}
    node::StepOut Step(const node::StepIn& in) override { return n->Step(in); }
};

bool write_all(int fd, const char* p, size_t len) {
    while (len > 0) {
        ssize_t w = ::write(fd, p, len);
        if (w <= 0) return false;
        p += w;
        len -= (size_t)w;
    }
    return true;
}

bool read_all(int fd, char* p, size_t len) {
    while (len > 0) {
        ssize_t r = ::read(fd, p, len);
        if (r <= 0) return false;
        p += r;
        len -= (size_t)r;
    }
    return true;
}

bool write_frame(int fd, const std::string& b) {
    unsigned char hdr[4];
    uint32_t n = (uint32_t)b.size();
    hdr[0] = (unsigned char)(n >> 24);
    hdr[1] = (unsigned char)(n >> 16);
    hdr[2] = (unsigned char)(n >> 8);
    hdr[3] = (unsigned char)n;
    if (!write_all(fd, (const char*)hdr, 4)) return false;
    return write_all(fd, b.data(), b.size());
}

bool read_frame(int fd, std::string& out) {
    unsigned char hdr[4];
    if (!read_all(fd, (char*)hdr, 4)) return false;
    uint32_t n = ((uint32_t)hdr[0] << 24) | ((uint32_t)hdr[1] << 16) | ((uint32_t)hdr[2] << 8) | hdr[3];
    if (n > (8u << 20)) return false;
    out.assign(n, '\0');
    if (n == 0) return true;
    return read_all(fd, &out[0], n);
}

Json msg_to_json(const node::Msg& m) {
    Json j = Json::object();
    j.set("src", Json::integer(m.src));
    j.set("dst", Json::integer(m.dst));
    j.set("req_seq", Json::integer((i64)m.req_seq));
    j.set("pkt", Json::integer((i64)m.pkt));
    j.set("kind", Json::string(m.kind));
    j.set("payload", Json::integer((i64)m.payload));
    return j;
}

node::Msg json_to_msg(const Json& j) {
    node::Msg m;
    m.src = (int)j.at("src").i64_or(0);
    m.dst = (int)j.at("dst").i64_or(0);
    m.req_seq = (u64)j.at("req_seq").i64_or(0);
    m.pkt = (u64)j.at("pkt").i64_or(0);
    m.kind = j.at("kind").str_or("");
    m.payload = (u64)j.at("payload").i64_or(0);
    return m;
}

std::string stepin_json(const node::StepIn& in) {
    Json j = Json::object();
    j.set("At", Json::integer(in.at));
    j.set("Kind", Json::string(in.kind));
    if (in.has_msg) j.set("Msg", msg_to_json(in.msg));
    else j.set("Msg", Json::null());
    return j.dump();
}

node::StepIn json_stepin(const Json& j) {
    node::StepIn in;
    in.at = j.at("At").i64_or(0);
    in.kind = j.at("Kind").str_or("");
    const Json* m = j.get("Msg");
    if (m && m->is_obj()) {
        in.msg = json_to_msg(*m);
        in.has_msg = true;
    }
    return in;
}

std::string stepout_json(const node::StepOut& out) {
    Json j = Json::object();
    Json arr = Json::array();
    for (const auto& w : out.wires) {
        Json wj = Json::object();
        wj.set("dst", Json::integer(w.dst));
        wj.set("pkt", Json::integer((i64)w.pkt));
        wj.set("delay_ns", Json::integer(w.delay_ns));
        wj.set("msg", msg_to_json(w.msg));
        arr.push(wj);
    }
    j.set("Wires", arr);
    j.set("TimerAt", Json::integer(out.timer_at));
    j.set("Done", Json::boolean(out.done));
    return j.dump();
}

node::StepOut json_stepout(const Json& j) {
    node::StepOut out;
    const Json* arr = j.get("Wires");
    if (arr && arr->is_arr()) {
        for (const auto& wj : arr->arr) {
            node::Wire w;
            w.dst = (int)wj.at("dst").i64_or(0);
            w.pkt = (u64)wj.at("pkt").i64_or(0);
            w.delay_ns = wj.at("delay_ns").i64_or(0);
            const Json* m = wj.get("msg");
            if (m && m->is_obj()) w.msg = json_to_msg(*m);
            out.wires.push_back(w);
        }
    }
    out.timer_at = j.at("TimerAt").i64_or(0);
    out.done = j.at("Done").bool_or(false);
    return out;
}

struct Flags {
    int nodes = 2;
    u64 seed = 7;
    i64 end_ms = 100;
    std::string out;
    int fault_node = -1;
    int fault_pct = 100;
    i64 fault_from_ms = 0;
    i64 fault_to_ms = 0;
    std::string sock;
    int id = -1;
};

void parse_flags(int argc, char** argv, Flags& f) {
    for (int i = 2; i < argc; i++) {
        std::string a = argv[i];
        while (starts_with(a, "-") && a.size() > 1 && a[1] == '-') a = a.substr(1);
        auto val = [&](const std::string& name) -> std::string {
            if (a == name || a == name.substr(1)) {
                if (i + 1 < argc) return argv[++i];
            }
            auto eq = a.find('=');
            std::string base = a.substr(0, eq);
            if (base == name || base == name.substr(1)) return a.substr(eq + 1);
            return "";
        };
        std::string v;
        if (!(v = val("--nodes")).empty()) { f.nodes = std::atoi(v.c_str()); continue; }
        if (!(v = val("--seed")).empty()) { f.seed = std::strtoull(v.c_str(), nullptr, 10); continue; }
        if (!(v = val("--end-ms")).empty()) { f.end_ms = std::atoll(v.c_str()); continue; }
        if (!(v = val("--out")).empty()) { f.out = v; continue; }
        if (!(v = val("--fault-node")).empty()) { f.fault_node = std::atoi(v.c_str()); continue; }
        if (!(v = val("--fault-pct")).empty()) { f.fault_pct = std::atoi(v.c_str()); continue; }
        if (!(v = val("--fault-from-ms")).empty()) { f.fault_from_ms = std::atoll(v.c_str()); continue; }
        if (!(v = val("--fault-to-ms")).empty()) { f.fault_to_ms = std::atoll(v.c_str()); continue; }
        if (!(v = val("--sock")).empty()) { f.sock = v; continue; }
        if (!(v = val("--id")).empty()) { f.id = std::atoi(v.c_str()); continue; }
    }
}

std::string hash_line(int node_id, int events, dkernel::Trace* tr) {
    char b[256];
    std::snprintf(b, sizeof b, "node=%d events=%d fnv1a=%016llx sha256=%s", node_id, events,
                  (unsigned long long)tr->FNV(), tr->SHA256().c_str());
    return b;
}

void write_trace(const std::string& out_dir, int id, dkernel::Trace* tr) {
    if (out_dir.empty()) return;
    make_dirs(out_dir);
    write_file(out_dir + "/trace-node" + std::to_string(id) + ".txt", tr->Text());
}

struct RemoteActor : sim::Actor {
    int fd;
    explicit RemoteActor(int f) : fd(f) {}
    node::StepOut Step(const node::StepIn& in) override {
        if (!write_frame(fd, stepin_json(in))) {
            std::fprintf(stderr, "lockstep write failed\n");
            std::exit(1);
        }
        std::string resp;
        if (!read_frame(fd, resp)) {
            std::fprintf(stderr, "lockstep read failed\n");
            std::exit(1);
        }
        Json j;
        if (!json_parse(resp, j)) {
            std::fprintf(stderr, "lockstep json failed\n");
            std::exit(1);
        }
        return json_stepout(j);
    }
};

int run_sim(const Flags& f) {
    auto t0 = std::chrono::steady_clock::now();
    i64 end_ns = f.end_ms * 1000000;
    std::vector<node::Node*> ns;
    std::vector<sim::Actor*> actors;
    for (int i = 0; i < f.nodes; i++) {
        node::Node* nd = new node::Node(node::Config{f.seed, i, f.nodes, end_ns});
        ns.push_back(nd);
        actors.push_back(new LocalActor(nd));
    }
    sim::Scheduler sched(f.seed, f.nodes, end_ns, actors);
    sched.fault.node = f.fault_node;
    sched.fault.pct = f.fault_pct;
    sched.fault.from_ns = f.fault_from_ms * 1000000;
    sched.fault.to_ns = f.fault_to_ms * 1000000;
    sim::Stats st = sched.Run();
    double wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("SIM seed=%llu nodes=%d end_ns=%lld steps=%d sent=%d delivered=%d dropped=%d wall_ms=%.3f\n",
                (unsigned long long)f.seed, f.nodes, (long long)end_ns, st.steps, st.sent, st.delivered,
                st.dropped, wall_ms);
    for (int i = 0; i < f.nodes; i++) {
        dkernel::Trace* tr = ns[i]->Trace();
        write_trace(f.out, i, tr);
        std::printf("NODE_HASH arm=sim %s\n", hash_line(i, (int)tr->lines.size(), tr).c_str());
    }
    return 0;
}

int run_coord(const Flags& f) {
    if (f.sock.empty()) {
        std::fprintf(stderr, "coord requires --sock\n");
        return 2;
    }
    remove_file(f.sock);
    int lfd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (lfd < 0) {
        std::fprintf(stderr, "socket failed\n");
        return 1;
    }
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, f.sock.c_str(), sizeof(addr.sun_path) - 1);
    if (::bind(lfd, (struct sockaddr*)&addr, sizeof addr) != 0) {
        std::fprintf(stderr, "bind failed: %s\n", f.sock.c_str());
        return 1;
    }
    if (::listen(lfd, 16) != 0) {
        std::fprintf(stderr, "listen failed\n");
        return 1;
    }
    std::vector<int> conns(f.nodes, -1);
    for (int i = 0; i < f.nodes; i++) {
        int c = ::accept(lfd, nullptr, nullptr);
        if (c < 0) {
            std::fprintf(stderr, "accept failed\n");
            return 1;
        }
        std::string frame;
        if (!read_frame(c, frame)) {
            std::fprintf(stderr, "hello read failed\n");
            return 1;
        }
        Json j;
        if (!json_parse(frame, j)) {
            std::fprintf(stderr, "hello parse failed\n");
            return 1;
        }
        int id = (int)j.at("ID").i64_or(-1);
        if (id < 0 || id >= f.nodes) {
            std::fprintf(stderr, "bad node id %d\n", id);
            return 1;
        }
        conns[id] = c;
    }
    std::vector<sim::Actor*> actors;
    for (int i = 0; i < f.nodes; i++) actors.push_back(new RemoteActor(conns[i]));
    auto t0 = std::chrono::steady_clock::now();
    i64 end_ns = f.end_ms * 1000000;
    sim::Scheduler sched(f.seed, f.nodes, end_ns, actors);
    sim::Stats st = sched.Run();
    double wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("COORD seed=%llu nodes=%d end_ns=%lld steps=%d sent=%d delivered=%d dropped=%d wall_ms=%.3f\n",
                (unsigned long long)f.seed, f.nodes, (long long)end_ns, st.steps, st.sent, st.delivered,
                st.dropped, wall_ms);
    for (int c : conns) ::close(c);
    ::close(lfd);
    return 0;
}

int dial_unix(const std::string& path) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof addr);
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (::connect(fd, (struct sockaddr*)&addr, sizeof addr) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

int run_node(const Flags& f) {
    if (f.id < 0 || f.sock.empty()) {
        std::fprintf(stderr, "node requires --id and --sock\n");
        return 2;
    }
    int fd = dial_unix(f.sock);
    if (fd < 0) {
        std::fprintf(stderr, "dial failed\n");
        return 1;
    }
    Json hello = Json::object();
    hello.set("ID", Json::integer(f.id));
    if (!write_frame(fd, hello.dump())) {
        std::fprintf(stderr, "hello write failed\n");
        return 1;
    }
    i64 end_ns = f.end_ms * 1000000;
    node::Node n(node::Config{f.seed, f.id, f.nodes, end_ns});
    while (true) {
        std::string frame;
        if (!read_frame(fd, frame)) break;
        Json j;
        if (!json_parse(frame, j)) break;
        node::StepIn in = json_stepin(j);
        node::StepOut out = n.Step(in);
        if (!write_frame(fd, stepout_json(out))) {
            std::fprintf(stderr, "step write failed\n");
            return 1;
        }
        if (in.kind == node::KindStop) break;
    }
    ::close(fd);
    dkernel::Trace* tr = n.Trace();
    write_trace(f.out, f.id, tr);
    std::printf("NODE_HASH arm=lockstep %s\n", hash_line(f.id, (int)tr->lines.size(), tr).c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: multid <sim|coord|node> [flags]\n");
        return 2;
    }
    std::string mode = argv[1];
    Flags f;
    parse_flags(argc, argv, f);
    if (mode == "sim") return run_sim(f);
    if (mode == "coord") return run_coord(f);
    if (mode == "node") return run_node(f);
    std::fprintf(stderr, "unknown mode \"%s\"\n", mode.c_str());
    return 2;
}

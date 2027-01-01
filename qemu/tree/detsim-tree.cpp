// detsim-tree.cpp — deterministic snapshot tree (minimal multiverse) on QEMU
// icount (ported from qemu/tree/detsim-tree). Nodes:
//   boot   root       cold boot -> guest prints TREE_READY H0=<state hash>
//   fork   snapshot   QMP stop + savevm "fork" (paused at TREE_READY)
//   leaf*  leaf       fresh QEMU loading snapshot "fork" + console input -> H_leaf
#include "../../tools/wb_util.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

const char* ICCOUNT = "shift=10,sleep=off,align=off";
const char* APPEND = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog";

std::string root_dir() { return dir_name(dir_name(dir_name(exe_dir()))); }  // repo root

double wall_s() {
    static auto t0 = std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
}

int connect_unix(const std::string& path, double timeout) {
    auto t0 = std::chrono::steady_clock::now();
    while (true) {
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        struct sockaddr_un addr;
        std::memset(&addr, 0, sizeof addr);
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
        if (::connect(fd, (struct sockaddr*)&addr, sizeof addr) == 0) return fd;
        ::close(fd);
        if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > timeout) return -1;
        usleep(20000);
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

struct QMP {
    int fd = -1;
    std::string buf;
    bool open(const std::string& path) {
        fd = connect_unix(path, 30);
        if (fd < 0) return false;
        Json req = Json::object();
        req.set("execute", Json::string("qmp_capabilities"));
        send_all(fd, req.dump() + "\n");
        return true;
    }
    bool readline(std::string& out) {
        while (true) {
            auto nl = buf.find('\n');
            if (nl != std::string::npos) {
                out = buf.substr(0, nl);
                buf.erase(0, nl + 1);
                return true;
            }
            char tmp[8192];
            ssize_t r = ::read(fd, tmp, sizeof tmp);
            if (r <= 0) return false;
            buf.append(tmp, (size_t)r);
        }
    }
    Json cmd(const std::string& execute, const Json& arguments, bool& ok) {
        ok = false;
        Json obj = Json::object();
        obj.set("execute", Json::string(execute));
        if (!arguments.is_null()) obj.set("arguments", arguments);
        send_all(fd, obj.dump() + "\n");
        while (true) {
            std::string line;
            if (!readline(line)) return Json();
            Json msg;
            if (!json_parse(line, msg)) continue;
            const Json* r = msg.get("return");
            if (r) {
                ok = true;
                return *r;
            }
            const Json* e = msg.get("error");
            if (e) return Json();
        }
    }
    std::string hmc(const std::string& line) {
        Json args = Json::object();
        args.set("command-line", Json::string(line));
        bool ok;
        Json r = cmd("human-monitor-command", args, ok);
        return r.is_str() ? r.str : "";
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

struct Serial {
    int fd = -1;
    std::string buf;
    std::mutex mu;
    bool done = false;
    bool open(const std::string& path) {
        fd = connect_unix(path, 30);
        if (fd < 0) return false;
        std::thread([this]() {
            while (true) {
                char tmp[4096];
                ssize_t r = ::read(fd, tmp, sizeof tmp);
                if (r <= 0) {
                    std::lock_guard<std::mutex> lk(mu);
                    done = true;
                    return;
                }
                std::lock_guard<std::mutex> lk(mu);
                buf.append(tmp, (size_t)r);
            }
        }).detach();
        return true;
    }
    void send(const std::string& data) { send_all(fd, data); }
    // wait for a fixed prefix and then extract hex chars; returns captured token
    bool wait_token(const std::string& prefix, std::string* group, size_t hex_len, double timeout = 180) {
        auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < timeout) {
            {
                std::lock_guard<std::mutex> lk(mu);
                auto p = buf.find(prefix);
                if (p != std::string::npos) {
                    size_t start = p + prefix.size();
                    if (group) {
                        size_t e = start;
                        while (e < buf.size() && std::isxdigit((unsigned char)buf[e]) && e - start < hex_len) e++;
                        if (e - start == hex_len) {
                            *group = buf.substr(start, hex_len);
                            return true;
                        }
                    } else return true;
                }
                if (done) return false;
            }
            usleep(20000);
        }
        return false;
    }
    void close() {
        if (fd >= 0) ::close(fd);
        fd = -1;
    }
};

std::string pretty(const Json& j, int indent) {
    std::string pad(indent, ' ');
    std::string pad2(indent + 2, ' ');
    if (j.is_obj()) {
        if (j.obj.empty()) return "{}";
        std::string o = "{\n";
        for (size_t i = 0; i < j.obj.size(); i++) {
            o += pad2 + "\"" + json_escape(j.obj[i].first) + "\": " + pretty(j.obj[i].second, indent + 2);
            if (i + 1 < j.obj.size()) o += ",";
            o += "\n";
        }
        return o + pad + "}";
    }
    if (j.is_arr()) {
        if (j.arr.empty()) return "[]";
        std::string o = "[\n";
        for (size_t i = 0; i < j.arr.size(); i++) {
            o += pad2 + pretty(j.arr[i], indent + 2);
            if (i + 1 < j.arr.size()) o += ",";
            o += "\n";
        }
        return o + pad + "]";
    }
    return j.dump();
}

struct Proc {
    pid_t pid = -1;
    FILE* errf = nullptr;
    QMP qmp;
    Serial serial;
};

bool spawn(const std::string& qemu, const std::string& kernel, const std::string& initrd,
           const std::string& disk, const std::string& qmp_path, const std::string& ser_path,
           const std::string& err_path, Proc& p) {
    remove_file(qmp_path);
    remove_file(ser_path);
    std::vector<std::string> cmd = {qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
                                    "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
                                    "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
                                    "-kernel", kernel, "-initrd", initrd,
                                    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none",
                                    "-append", APPEND,
                                    "-drive", "file=" + disk + ",if=none,id=rr",
                                    "-icount", ICCOUNT,
                                    "-qmp", "unix:" + qmp_path + ",server=on,wait=off",
                                    "-serial", "unix:" + ser_path + ",server=on,wait=off"};
    p.errf = std::fopen(err_path.c_str(), "ab");
    pid_t pid = ::fork();
    if (pid == 0) {
        FILE* devnull = std::fopen("/dev/null", "wb");
        if (devnull) ::dup2(::fileno(devnull), 1);
        if (p.errf) ::dup2(::fileno(p.errf), 2);
        std::vector<char*> cargs;
        for (auto& a : cmd) cargs.push_back(const_cast<char*>(a.c_str()));
        cargs.push_back(nullptr);
        ::execvp(cargs[0], cargs.data());
        _exit(127);
    }
    p.pid = pid;
    if (!p.qmp.open(qmp_path)) return false;
    if (!p.serial.open(ser_path)) return false;
    return true;
}

void cleanup(Proc& p) {
    Json args = Json::null();
    bool ok;
    p.qmp.cmd("quit", args, ok);
    for (int i = 0; i < 150; i++) {
        int st = 0;
        pid_t r = ::waitpid(p.pid, &st, WNOHANG);
        if (r == p.pid) {
            p.pid = -1;
            break;
        }
        usleep(100000);
    }
    if (p.pid > 0) {
        ::kill(p.pid, SIGKILL);
        int st = 0;
        ::waitpid(p.pid, &st, 0);
        p.pid = -1;
    }
    p.serial.close();
    p.qmp.close();
    if (p.errf) std::fclose(p.errf);
}

std::string run_branch(const std::string& qemu, const std::string& kernel, const std::string& initrd,
                       const std::string& disk, const std::string& qmp, const std::string& ser,
                       const std::string& snapshot, const std::string& inp, const std::string& err) {
    Proc p;
    if (!spawn(qemu, kernel, initrd, disk, qmp, ser, err, p)) return "";
    bool ok;
    p.qmp.cmd("stop", Json::null(), ok);
    std::string lv = p.qmp.hmc("loadvm " + snapshot);
    if (lv.find("Error") != std::string::npos) {
        std::printf("loadvm %s failed: %s\n", snapshot.c_str(), lv.c_str());
        cleanup(p);
        return "";
    }
    p.serial.send(inp + "\n");
    p.qmp.cmd("cont", Json::null(), ok);
    std::string h;
    p.serial.wait_token("H=", &h, 64);
    cleanup(p);
    return h;
}

Json load_tree_raw(const std::string& dir) {
    std::string text;
    read_file(dir + "/tree.json", text);
    Json j;
    json_parse(text, j);
    return j;
}

struct LeafSpec {
    std::string name, input;
};

Json build_tree(const std::string& outdir, const std::string& qemu, const std::string& kernel,
                const std::string& initrd, const std::vector<LeafSpec>& leaves) {
    make_dirs(outdir);
    std::string disk = outdir + "/disk.qcow2";
    std::string qmp1 = outdir + "/qmp1.sock";
    std::string ser1 = outdir + "/ser1.sock";
    for (auto& p : {disk, qmp1, ser1}) remove_file(p);
    std::string qimg = join_path(dir_name(qemu), "qemu-img");
    if (!path_exists(qimg)) qimg = "qemu-img";
    std::string o;
    run_capture({qimg, "create", "-f", "qcow2", disk, "64M"}, o);
    Proc p1;
    if (!spawn(qemu, kernel, initrd, disk, qmp1, ser1, outdir + "/qemu-boot.stderr", p1)) {
        std::printf("boot spawn failed\n");
        return Json();
    }
    std::string h_root;
    if (!p1.serial.wait_token("TREE_READY H0=", &h_root, 64)) {
        std::printf("TREE_READY timeout\n");
        cleanup(p1);
        return Json();
    }
    bool ok;
    p1.qmp.cmd("stop", Json::null(), ok);
    bool saved = false;
    for (int attempt = 0; attempt < 20; attempt++) {
        std::string last = p1.qmp.hmc("savevm fork");
        if (last.find("Error") == std::string::npos) {
            saved = true;
            break;
        }
        p1.qmp.cmd("cont", Json::null(), ok);
        usleep(50000);
        p1.qmp.cmd("stop", Json::null(), ok);
    }
    cleanup(p1);
    if (!saved) {
        std::printf("savevm fork failed\n");
        return Json();
    }
    Json nodes = Json::object();
    {
        Json boot = Json::object();
        boot.set("kind", Json::string("root"));
        boot.set("parent", Json::null());
        boot.set("edge", Json::null());
        boot.set("hash", Json::string(h_root));
        boot.set("state", Json::string("cold boot; guest prints TREE_READY H0"));
        nodes.set("boot", boot);
        Json fork = Json::object();
        fork.set("kind", Json::string("snapshot"));
        fork.set("parent", Json::string("boot"));
        fork.set("edge", Json::string("savevm fork"));
        fork.set("snapshot", Json::string("fork"));
        fork.set("hash", Json::string(h_root));
        fork.set("state", Json::string("QMP stop + savevm fork; paused at TREE_READY"));
        nodes.set("fork", fork);
    }
    for (size_t i = 0; i < leaves.size(); i++) {
        std::string qmp = outdir + "/qmp-leaf" + std::to_string(i) + ".sock";
        std::string ser = outdir + "/ser-leaf" + std::to_string(i) + ".sock";
        std::string err = outdir + "/qemu-leaf" + std::to_string(i) + ".stderr";
        std::string h = run_branch(qemu, kernel, initrd, disk, qmp, ser, "fork", leaves[i].input, err);
        Json leaf = Json::object();
        leaf.set("kind", Json::string("leaf"));
        leaf.set("parent", Json::string("fork"));
        Json edge = Json::object();
        edge.set("input", Json::string(leaves[i].input));
        edge.set("op", Json::string("console"));
        leaf.set("edge", edge);
        leaf.set("snapshot", Json::string("fork"));
        leaf.set("hash", Json::string(h));
        nodes.set(leaves[i].name, leaf);
    }
    Json tree = Json::object();
    tree.set("schema", Json::string("detsim-tree v1"));
    tree.set("root", Json::string("boot"));
    Json cfg = Json::object();
    cfg.set("icount", Json::string(ICCOUNT));
    cfg.set("append", Json::string(APPEND));
    cfg.set("qemu", Json::string(base_name(qemu)));
    cfg.set("kernel", Json::string(base_name(kernel)));
    cfg.set("initrd", Json::string(base_name(initrd)));
    tree.set("config", cfg);
    tree.set("nodes", nodes);
    write_file(outdir + "/tree.json", pretty(tree, 0) + "\n");
    return tree;
}

std::vector<std::string> node_names(const Json& tree) {
    std::vector<std::string> out;
    const Json* nodes = tree.get("nodes");
    if (nodes && nodes->is_obj())
        for (auto& kv : nodes->obj) out.push_back(kv.first);
    return out;
}

}  // namespace

int main(int argc, char** argv) {
    std::string root = root_dir();
    std::string qemu = home_dir() + "/qemu-8.2.2/build/qemu-system-x86_64";
    std::string kernel = root + "/qemu/tree/vmlinuz-virt";
    std::string initrd = root + "/qemu/tree/initramfs.cpio.gz";
    if (const char* wbk = std::getenv("WB_KERNEL")) {
        if (*wbk) kernel = wbk;
    }
    std::vector<LeafSpec> leaves;
    bool leaves_set = false;
    std::vector<std::string> pos;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--qemu" && i + 1 < argc) qemu = argv[++i];
        else if (a == "--kernel" && i + 1 < argc) kernel = argv[++i];
        else if (a == "--initrd" && i + 1 < argc) initrd = argv[++i];
        else if (a == "--leaf" && i + 1 < argc) {
            std::string spec = argv[++i];
            auto eq = spec.find('=');
            if (eq == std::string::npos) {
                std::printf("--leaf wants NAME=INPUT\n");
                return 2;
            }
            leaves_set = true;
            leaves.push_back({spec.substr(0, eq), spec.substr(eq + 1)});
        } else pos.push_back(a);
    }
    if (!leaves_set) leaves = {{"leaf-a", "alpha"}, {"leaf-b", "beta"}};
    if (pos.empty()) {
        std::printf("usage: detsim-tree build|list|show|path|replay|direct|verify ...\n");
        return 2;
    }
    std::string cmd = pos[0];
    if (cmd == "build") {
        if (pos.size() < 2) return 2;
        Json t = build_tree(pos[1], qemu, kernel, initrd, leaves);
        auto names = node_names(t);
        std::printf("built tree in %s: %zu nodes\n", pos[1].c_str(), names.size());
        const Json* nodes = t.get("nodes");
        for (auto& n : names)
            std::printf("  %-8s %-8s hash=%s\n", n.c_str(),
                        nodes->at(n).at("kind").str_or("").c_str(),
                        nodes->at(n).at("hash").str_or("").c_str());
        return 0;
    }
    if (cmd == "list") {
        Json t = load_tree_raw(pos[1]);
        auto names = node_names(t);
        const Json* nodes = t.get("nodes");
        std::printf("root %s  (%zu nodes)\n", t.at("root").str_or("").c_str(), names.size());
        for (auto& n : names) {
            const Json& nd = nodes->at(n);
            std::string parent = nd.at("parent").is_str() ? nd.at("parent").str : "-";
            std::string edge;
            if (nd.get("edge") && !nd.at("edge").is_null()) edge = " edge=" + nd.at("edge").dump();
            std::printf("%-8s kind=%-8s parent=%-5s hash=%s%s\n", n.c_str(),
                        nd.at("kind").str_or("").c_str(), parent.c_str(),
                        nd.at("hash").str_or("").c_str(), edge.c_str());
        }
        return 0;
    }
    if (cmd == "show") {
        if (pos.size() < 3) return 2;
        Json t = load_tree_raw(pos[1]);
        std::printf("%s\n", pretty(t.at("nodes").at(pos[2]), 0).c_str());
        return 0;
    }
    if (cmd == "path") {
        if (pos.size() < 3) return 2;
        Json t = load_tree_raw(pos[1]);
        std::vector<std::string> chain;
        std::string cur = pos[2];
        while (true) {
            chain.push_back(cur);
            const Json& nd = t.at("nodes").at(cur);
            if (!nd.at("parent").is_str()) break;
            cur = nd.at("parent").str;
        }
        std::string out;
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
            if (!out.empty()) out += " -> ";
            out += *it;
        }
        std::printf("%s\n", out.c_str());
        return 0;
    }
    if (cmd == "replay" || cmd == "direct") {
        if (pos.size() < 3) return 2;
        std::string dir = pos[1], name = pos[2];
        Json t = load_tree_raw(dir);
        const Json& node = t.at("nodes").at(name);
        if (node.at("kind").str_or("") != "leaf") {
            std::printf("%s is not a leaf\n", name.c_str());
            return 1;
        }
        std::string input = node.at("edge").at("input").str_or("");
        if (cmd == "replay") {
            std::string h = run_branch(qemu, kernel, initrd, dir + "/disk.qcow2", dir + "/qmp-r.sock",
                                       dir + "/ser-r.sock", node.at("snapshot").str_or("fork"), input,
                                       dir + "/qemu-replay.stderr");
            bool ok = h == node.at("hash").str_or("");
            std::printf("REPLAY %s from snapshot %s with input=\"%s\" -> H=%s  %s\n", name.c_str(),
                        node.at("snapshot").str_or("").c_str(), input.c_str(), h.c_str(),
                        ok ? "MATCH" : ("MISMATCH (recorded " + node.at("hash").str_or("") + ")").c_str());
            return ok ? 0 : 1;
        }
        std::string td = "/tmp/wb-tree-direct-" + std::to_string((long long)getpid());
        make_dirs(td);
        std::string disk = td + "/direct.qcow2";
        std::string qimg = join_path(dir_name(qemu), "qemu-img");
        if (!path_exists(qimg)) qimg = "qemu-img";
        std::string o;
        run_capture({qimg, "create", "-f", "qcow2", disk, "64M"}, o);
        Proc p;
        if (!spawn(qemu, kernel, initrd, disk, td + "/qmp.sock", td + "/ser.sock", td + "/qemu.stderr", p)) {
            std::printf("direct spawn failed\n");
            return 1;
        }
        std::string h0;
        p.serial.wait_token("TREE_READY H0=", &h0, 64);
        p.serial.send(input + "\n");
        std::string h;
        p.serial.wait_token("H=", &h, 64);
        cleanup(p);
        bool ok = h0 == t.at("nodes").at("boot").at("hash").str_or("") && h == node.at("hash").str_or("");
        std::printf("DIRECT %s cold boot, input=\"%s\" -> H0=%s H=%s  %s\n", name.c_str(), input.c_str(),
                    h0.substr(0, 16).c_str(), h.substr(0, 16).c_str(),
                    ok ? "MATCH" : ("MISMATCH (tree: leaf " + node.at("hash").str_or("").substr(0, 16) + ")").c_str());
        return ok ? 0 : 1;
    }
    if (cmd == "verify") {
        if (pos.size() < 2) return 2;
        std::string dir = pos[1];
        Json t0 = load_tree_raw(dir);
        std::string td = "/tmp/wb-tree-verify-" + std::to_string((long long)getpid());
        Json t1 = build_tree(td, qemu, kernel, initrd, leaves);
        std::vector<std::string> bad;
        for (auto& n : node_names(t0)) {
            std::string h0 = t0.at("nodes").at(n).at("hash").str_or("");
            std::string h1 = t1.at("nodes").at(n).at("hash").str_or("");
            if (h0 != h1) bad.push_back(n);
            std::printf("VERIFY %-8s hash=%s %s\n", n.c_str(), h1.c_str(), h0 == h1 ? "MATCH" : "MISMATCH");
        }
        bool ok = bad.empty();
        std::printf("VERIFY_RESULT %s (%zu nodes)\n", ok ? "PASS" : "FAIL", node_names(t0).size());
        return ok ? 0 : 1;
    }
    std::printf("unknown command %s\n", cmd.c_str());
    return 2;
}

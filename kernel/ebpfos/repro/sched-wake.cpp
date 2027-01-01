// Deterministic placement probe: parent writes to a pipe; 8 children wake from read() in the
// parent's syscall context. Prints RESULT_JSON with per-phase CPU histograms.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static unsigned getcpu() {
    unsigned x = 0;
    syscall(309, &x, nullptr, nullptr);
    return x;
}

static std::string trial() {
    int r[2], rr[2];
    if (pipe(r) != 0 || pipe(rr) != 0) return "{}";
    std::vector<pid_t> kids;
    for (int i = 0; i < 8; i++) {
        pid_t pid = fork();
        if (pid == 0) {
            close(r[1]);
            close(rr[0]);
            char c;
            ssize_t ignored = read(r[0], &c, 1);
            (void)ignored;
            unsigned cpu = getcpu();
            std::string s = std::to_string(cpu) + "\n";
            ssize_t w = write(rr[1], s.data(), s.size());
            (void)w;
            _exit(0);
        }
        kids.push_back(pid);
    }
    close(r[0]);
    close(rr[1]);
    usleep(150000);
    char buf[8] = {'x', 'x', 'x', 'x', 'x', 'x', 'x', 'x'};
    ssize_t w = write(r[1], buf, 8);
    (void)w;
    close(r[1]);
    for (pid_t p : kids) waitpid(p, nullptr, 0);
    char out[4096];
    std::string data;
    while (true) {
        ssize_t n = read(rr[0], out, sizeof out);
        if (n <= 0) break;
        data.append(out, (size_t)n);
    }
    close(rr[0]);
    std::map<std::string, int> hist;
    for (auto& tok : wbu::split_ws(data)) hist[tok]++;
    std::string j = "{";
    bool first = true;
    for (auto& kv : hist) {
        if (!first) j += ", ";
        j += "\"" + kv.first + "\": " + std::to_string(kv.second);
        first = false;
    }
    return j + "}";
}

static bool ebpfos(const std::vector<std::string>& args, std::string& out) {
    std::vector<std::string> argv = {"ebpfos"};
    for (auto& a : args) argv.push_back(a);
    int rc = wbu::run_capture(argv, out, "");
    std::printf("ebpfos");
    for (auto& a : args) std::printf(" %s", a.c_str());
    std::printf(" -> %d %s\n", rc, wbu::trim(out).c_str());
    std::fflush(stdout);
    return rc == 0;
}

int main() {
    std::string group = "/sys/fs/cgroup/detsim-g3s";
    mkdir(group.c_str(), 0755);
    std::vector<std::string> before = {trial(), trial(), trial()};
    wbu::write_file(group + "/cgroup.procs", std::to_string(getpid()) + "\n");
    std::vector<std::string> pubs;
    std::string out;
    if (ebpfos({"publish", "sched.component", "--scope", "cgroup", "--cgroup", group}, out)) {
        wbu::Json j;
        if (wbu::json_parse(out, j)) {
            const wbu::Json* id = j.get("id");
            if (id) pubs.push_back(id->str_or(""));
        }
    }
    std::vector<std::string> published = {trial(), trial(), trial()};
    for (auto& pid : pubs) {
        std::string o;
        ebpfos({"rollback", pid}, o);
    }
    std::vector<std::string> after = {trial(), trial(), trial()};
    auto arr = [](const std::vector<std::string>& v) {
        std::string s = "[";
        for (size_t i = 0; i < v.size(); i++) s += (i ? ", " : "") + v[i];
        return s + "]";
    };
    std::printf("RESULT_JSON {\"before\": %s, \"published\": %s, \"after\": %s}\n", arr(before).c_str(),
                arr(published).c_str(), arr(after).c_str());
    return 0;
}

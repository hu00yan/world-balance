// Guest driver for the minimal eBPFOS copy_table repro: publishes sched.component for one cgroup,
// probes CPUs from a worker inside that cgroup and from the parent outside it, rolls back.
// Usage: run [worker]
#include <algorithm>
#include <atomic>
#include <chrono>
#include <iostream>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static unsigned getcpu() {
    unsigned cpu = 0;
    syscall(309, nullptr, &cpu, nullptr);
    return cpu;
}

static std::string probe() {
    std::vector<std::vector<unsigned>> outs(6);
    std::vector<std::thread> ts;
    for (int k = 0; k < 6; k++) {
        ts.emplace_back([&outs, k]() {
            std::vector<unsigned> seen;
            auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
            while (std::chrono::steady_clock::now() < end) {
                unsigned c = getcpu();
                bool dup = false;
                for (unsigned v : seen) if (v == c) dup = true;
                if (!dup) seen.push_back(c);
                volatile unsigned long x = 0;
                for (int i = 0; i < 2000; i++) x += (unsigned long)i;
            }
            std::sort(seen.begin(), seen.end());
            outs[k] = seen;
        });
    }
    for (auto& t : ts) t.join();
    std::vector<unsigned> cpus;
    for (auto& s : outs)
        for (unsigned c : s) {
            bool dup = false;
            for (unsigned v : cpus) if (v == c) dup = true;
            if (!dup) cpus.push_back(c);
        }
    std::sort(cpus.begin(), cpus.end());
    std::string j = "{\"thread_cpus\": [";
    for (size_t i = 0; i < outs.size(); i++) {
        if (i) j += ", ";
        j += "[";
        for (size_t k = 0; k < outs[i].size(); k++) j += (k ? ", " : "") + std::to_string(outs[i][k]);
        j += "]";
    }
    j += "], \"distinct_cpus\": [";
    for (size_t i = 0; i < cpus.size(); i++) j += (i ? ", " : "") + std::to_string(cpus[i]);
    j += "]}";
    return j;
}

static void worker_loop() {
    std::string line;
    while (std::getline(std::cin, line)) {
        if (wbu::trim(line) == "quit") break;
        std::printf("%s\n", probe().c_str());
        std::fflush(stdout);
    }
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

int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "worker") {
        worker_loop();
        return 0;
    }
    std::string dmesg;
    wbu::run_capture({"sh", "-c", "dmesg | grep -m1 max_arch_pfn"}, dmesg, "");
    std::printf("PAGING %s\n", wbu::trim(dmesg).c_str());
    std::string cmdline;
    wbu::read_file("/proc/cmdline", cmdline);
    std::printf("CMDLINE %s\n", wbu::trim(cmdline).c_str());

    std::string group = "/sys/fs/cgroup/detsim-g3s";
    mkdir(group.c_str(), 0755);
    int to_child[2], from_child[2];
    if (pipe(to_child) != 0 || pipe(from_child) != 0) return 1;
    pid_t w = fork();
    if (w == 0) {
        dup2(to_child[0], 0);
        dup2(from_child[1], 1);
        close(to_child[0]);
        close(to_child[1]);
        close(from_child[0]);
        close(from_child[1]);
        execl("/proc/self/exe", "run", "worker", (char*)nullptr);
        _exit(127);
    }
    close(to_child[0]);
    close(from_child[1]);
    wbu::write_file(group + "/cgroup.procs", std::to_string(w) + "\n");
    FILE* wf = fdopen(to_child[1], "w");
    FILE* rf = fdopen(from_child[0], "r");
    auto inside = [&]() -> std::string {
        fwrite("x\n", 1, 2, wf);
        fflush(wf);
        char buf[65536];
        if (!fgets(buf, sizeof buf, rf)) return "{}";
        return wbu::trim(buf);
    };
    std::string before_in = inside();
    std::string before_out = probe();
    std::vector<std::string> pubs;
    std::string out;
    if (ebpfos({"publish", "sched.component", "--scope", "cgroup", "--cgroup", group}, out)) {
        wbu::Json j;
        if (wbu::json_parse(out, j)) {
            const wbu::Json* id = j.get("id");
            if (id) pubs.push_back(id->str_or(""));
        }
    }
    std::string pub_in = inside();
    std::string pub_out = probe();
    for (auto& pid : pubs) {
        std::string o;
        ebpfos({"rollback", pid}, o);
    }
    std::string after_in = inside();
    std::string after_out = probe();
    std::string rows = "{";
    rows += "\"before\": {\"inside\": " + before_in + ", \"outside\": " + before_out + "}";
    rows += ", \"published\": {\"inside\": " + pub_in + ", \"outside\": " + pub_out + "}";
    rows += ", \"after\": {\"inside\": " + after_in + ", \"outside\": " + after_out + "}";
    rows += "}";
    std::printf("RESULT_JSON %s\n", rows.c_str());
    wbu::write_file("/output/result.json", rows + "\n");
    fwrite("quit\n", 1, 5, wf);
    fflush(wf);
    int st = 0;
    waitpid(w, &st, 0);
    return 0;
}

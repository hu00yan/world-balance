// Shared QEMU runner helpers for the b2 measurement tools (C++ port).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

struct QemuRun {
    double wall_bench = -1;
    int rc = -1;
    std::vector<std::string> lines;
};

inline double now_mono() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

inline QemuRun run_qemu(const std::vector<std::string>& cmd, int timeout_sec = 300) {
    QemuRun r;
    int pfd[2];
    if (pipe(pfd) != 0) return r;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]);
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[1]);
        std::vector<char*> av;
        for (auto& a : cmd) av.push_back(const_cast<char*>(a.c_str()));
        av.push_back(nullptr);
        execvp(av[0], av.data());
        _exit(127);
    }
    close(pfd[1]);
    FILE* f = fdopen(pfd[0], "r");
    char buf[8192];
    double t0 = 0, t1 = 0;
    while (fgets(buf, sizeof buf, f)) {
        std::string s(buf);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (s.find("BENCH_START") != std::string::npos) t0 = now_mono();
        if (s.find("BENCH_END") != std::string::npos) t1 = now_mono();
        r.lines.push_back(s);
    }
    fclose(f);
    double deadline = now_mono() + timeout_sec;
    int status = 0;
    while (true) {
        pid_t w = waitpid(pid, &status, WNOHANG);
        if (w == pid) break;
        if (now_mono() > deadline) { kill(pid, SIGKILL); waitpid(pid, &status, 0); break; }
        struct timespec ts = {0, 10 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    r.rc = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    r.wall_bench = (t0 > 0 && t1 > 0) ? (t1 - t0) : -1;
    return r;
}

inline std::string first_with_prefix(const std::vector<std::string>& lines, const std::string& pfx) {
    for (auto& l : lines) if (l.rfind(pfx, 0) == 0) return l;
    return "";
}

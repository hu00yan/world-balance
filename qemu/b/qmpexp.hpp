// Shared QMP driver for the qemu/b savevm/loadvm branching experiments (C++ port).
#pragma once
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#include "../../tools/wb_util.hpp"

namespace qmpexp {

inline double now_s() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

struct QMP {
    int fd = -1;
    FILE* f = nullptr;
    bool connect_unix(const std::string& path, int tries = 500) {
        for (int i = 0; i < tries; i++) {
            if (wbu::path_exists(path)) {
                fd = socket(AF_UNIX, SOCK_STREAM, 0);
                struct sockaddr_un sa;
                std::memset(&sa, 0, sizeof sa);
                sa.sun_family = AF_UNIX;
                std::snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path.c_str());
                if (connect(fd, (struct sockaddr*)&sa, sizeof sa) == 0) {
                    f = fdopen(fd, "r+");
                    cmd("qmp_capabilities");
                    return true;
                }
                close(fd);
                fd = -1;
            }
            struct timespec ts = {0, 20 * 1000 * 1000};
            nanosleep(&ts, nullptr);
        }
        return false;
    }
    std::string cmd(const std::string& execute, const std::string& arguments = "") {
        std::string line = "{\"execute\": \"" + execute + "\"";
        if (!arguments.empty()) line += ", \"arguments\": " + arguments;
        line += "}\n";
        fwrite(line.c_str(), 1, line.size(), f);
        fflush(f);
        char buf[8192];
        while (true) {
            if (!fgets(buf, sizeof buf, f)) return "";
            std::string msg(buf);
            if (msg.find("\"return\"") != std::string::npos || msg.find("\"error\"") != std::string::npos) return msg;
        }
    }
    std::string hmc(const std::string& cmdline) {
        return cmd("human-monitor-command", "{\"command-line\": \"" + cmdline + "\"}");
    }
};

inline std::string read_serial(const std::string& path) {
    std::string s;
    wbu::read_file(path, s);
    return s;
}

inline std::vector<std::string> hs(const std::string& serial_path) {
    std::vector<std::string> out;
    for (auto& l : wbu::split_lines(read_serial(serial_path)))
        if (l.rfind("H=", 0) == 0) out.push_back(l);
    return out;
}

inline std::string wait_sub(const std::string& serial_path, const std::string& sub, double timeout = 120) {
    double t0 = now_s();
    while (now_s() - t0 < timeout) {
        if (read_serial(serial_path).find(sub) != std::string::npos) return sub;
        struct timespec ts = {0, 20 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    std::printf("timeout waiting for %s\n", sub.c_str());
    return "";
}

inline std::string wait_h(const std::string& serial_path, int count, double timeout = 180) {
    double t0 = now_s();
    while (now_s() - t0 < timeout) {
        auto h = hs(serial_path);
        if ((int)h.size() >= count) return h[count - 1];
        struct timespec ts = {0, 20 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    std::printf("timeout waiting for H#%d\n", count);
    return "";
}

inline void sleep_s(double s) {
    struct timespec ts;
    ts.tv_sec = (time_t)s;
    ts.tv_nsec = (long)((s - (double)ts.tv_sec) * 1e9);
    nanosleep(&ts, nullptr);
}

struct Proc {
    pid_t pid = -1;
    int run(const std::vector<std::string>& cmd, const std::string& errlog) {
        pid = fork();
        if (pid == 0) {
            FILE* err = fopen(errlog.c_str(), "ab");
            if (err) { dup2(fileno(err), 2); fclose(err); }
            FILE* devnull = fopen("/dev/null", "wb");
            if (devnull) { dup2(fileno(devnull), 1); fclose(devnull); }
            std::vector<char*> av;
            for (auto& c : cmd) av.push_back(const_cast<char*>(c.c_str()));
            av.push_back(nullptr);
            execvp(av[0], av.data());
            _exit(127);
        }
        return pid;
    }
    void terminate() {
        if (pid > 0) kill(pid, SIGTERM);
    }
    void wait(int secs = 15) {
        if (pid <= 0) return;
        double t0 = now_s();
        int st = 0;
        while (now_s() - t0 < secs) {
            if (waitpid(pid, &st, WNOHANG) == pid) { pid = -1; return; }
            struct timespec ts = {0, 20 * 1000 * 1000};
            nanosleep(&ts, nullptr);
        }
        kill(pid, SIGKILL);
        waitpid(pid, &st, 0);
        pid = -1;
    }
};

}  // namespace qmpexp

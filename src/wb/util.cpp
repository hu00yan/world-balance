// util.cpp — implementation of wb process / filesystem helpers.
#include "util.hpp"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace wb {

std::string trim(const std::string& s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r' || s[b] == '\n')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r' || s[e - 1] == '\n')) e--;
    return s.substr(b, e - b);
}

std::vector<std::string> split_lines(const std::string& s) {
    std::vector<std::string> lines;
    std::string cur;
    for (char c : s) {
        if (c == '\n') {
            lines.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

bool starts_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}
bool ends_with(const std::string& s, const std::string& p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}
std::string to_lower(std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

bool write_file(const std::string& path, const std::string& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(data.data(), (std::streamsize)data.size());
    return (bool)f;
}

bool path_exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}
bool is_dir(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool is_executable(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode) && access(p.c_str(), X_OK) == 0;
}

bool make_dirs(const std::string& p) {
    std::error_code ec;
    fs::create_directories(fs::path(p), ec);
    return !ec;
}

bool remove_all(const std::string& p) {
    std::error_code ec;
    fs::remove_all(fs::path(p), ec);
    return !ec;
}

bool copy_tree(const std::string& src, const std::string& dst) {
    std::error_code ec;
    fs::copy(fs::path(src), fs::path(dst),
             fs::copy_options::recursive | fs::copy_options::copy_symlinks |
                 fs::copy_options::overwrite_existing,
             ec);
    return !ec;
}

std::string cwd_str() {
    char buf[4096];
    if (getcwd(buf, sizeof buf)) return std::string(buf);
    return ".";
}

std::string home_dir() {
    const char* h = getenv("HOME");
    return h ? std::string(h) : std::string(".");
}

std::string exe_path() {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = 0;
        return std::string(buf);
    }
    return std::string();
}

bool is_abs_path(const std::string& p) { return !p.empty() && p[0] == '/'; }

std::string abspath(const std::string& p) {
    if (p.empty()) return cwd_str();
    if (is_abs_path(p)) return p;
    return join_path(cwd_str(), p);
}

std::string join_path(const std::string& a, const std::string& b) {
    if (b.empty()) return a;
    if (!a.empty() && a.back() == '/') return a + b;
    return a + "/" + b;
}
std::string dir_name(const std::string& p) {
    size_t pos = p.find_last_of('/');
    if (pos == std::string::npos) return ".";
    if (pos == 0) return "/";
    return p.substr(0, pos);
}
std::string base_name(const std::string& p) {
    size_t pos = p.find_last_of('/');
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string which(const std::string& name) {
    if (name.find('/') != std::string::npos) return is_executable(name) ? name : "";
    const char* path = getenv("PATH");
    if (!path) return "";
    std::string p(path);
    size_t start = 0;
    while (start <= p.size()) {
        size_t end = p.find(':', start);
        std::string dir = (end == std::string::npos) ? p.substr(start) : p.substr(start, end - start);
        if (dir.empty()) dir = ".";
        std::string cand = join_path(dir, name);
        if (is_executable(cand)) return cand;
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return "";
}

std::string find_ftlc() {
    const char* env = getenv("FTLC");
    if (env && *env && is_executable(env)) return std::string(env);
    std::string w = which("ftlc");
    if (!w.empty()) return w;
    std::string home = home_dir() + "/ftlc";
    if (is_executable(home)) return home;
    return "";
}

std::string quote_cmd(const std::vector<std::string>& argv) {
    std::string out;
    for (size_t i = 0; i < argv.size(); i++) {
        if (i) out += " ";
        bool simple = !argv[i].empty();
        for (char c : argv[i]) {
            if (!(std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.' || c == '/' ||
                  c == ':' || c == '=' || c == ',' || c == '+'))
                simple = false;
        }
        if (simple) {
            out += argv[i];
        } else {
            out += "'";
            for (char c : argv[i]) {
                if (c == '\'')
                    out += "'\\''";
                else
                    out.push_back(c);
            }
            out += "'";
        }
    }
    return out;
}

static char** to_cargs(const std::vector<std::string>& argv) {
    char** cargs = (char**)malloc(sizeof(char*) * (argv.size() + 1));
    for (size_t i = 0; i < argv.size(); i++) cargs[i] = strdup(argv[i].c_str());
    cargs[argv.size()] = nullptr;
    return cargs;
}
static void free_cargs(char** cargs, size_t n) {
    for (size_t i = 0; i < n; i++) free(cargs[i]);
    free(cargs);
}

int run_capture(const std::vector<std::string>& argv, std::string& out, const std::string& cwd) {
    out.clear();
    if (argv.empty()) return -1;
    int pfd[2];
    if (pipe(pfd) != 0) return -1;
    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return -1;
    }
    if (pid == 0) {
        if (!cwd.empty()) {
            if (chdir(cwd.c_str()) != 0) _exit(127);
        }
        dup2(pfd[1], STDOUT_FILENO);
        dup2(pfd[1], STDERR_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        char** cargs = to_cargs(argv);
        execvp(cargs[0], cargs);
        _exit(127);
    }
    close(pfd[1]);
    char buf[8192];
    ssize_t n;
    while ((n = read(pfd[0], buf, sizeof buf)) > 0) out.append(buf, (size_t)n);
    close(pfd[0]);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

int run_inherit(const std::vector<std::string>& argv, const std::string& cwd) {
    if (argv.empty()) return -1;
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (!cwd.empty()) {
            if (chdir(cwd.c_str()) != 0) _exit(127);
        }
        char** cargs = to_cargs(argv);
        execvp(cargs[0], cargs);
        _exit(127);
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
}

std::string timestamp() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    localtime_r(&t, &tm);
    char buf[64];
    strftime(buf, sizeof buf, "%Y%m%d-%H%M%S", &tm);
    return std::string(buf);
}

std::string json_escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if ((unsigned char)c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", (unsigned)(unsigned char)c);
                    out += b;
                } else {
                    out.push_back(c);
                }
        }
    }
    return out;
}

std::string mkdtemp_str(const std::string& prefix) {
    std::string tmpl = prefix + "XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* r = mkdtemp(buf.data());
    return r ? std::string(r) : std::string();
}

bool ArgParser::take_value(const std::string& name, std::string& out) {
    if (i >= args.size()) return false;
    if (args[i] == name) {
        if (i + 1 >= args.size()) return false;
        out = args[i + 1];
        i += 2;
        return true;
    }
    if (starts_with(args[i], name + "=")) {
        out = args[i].substr(name.size() + 1);
        i += 1;
        return true;
    }
    return false;
}

bool ArgParser::take_flag(const std::string& name) {
    if (i < args.size() && args[i] == name) {
        i++;
        return true;
    }
    return false;
}

bool ArgParser::take_int(const std::string& name, long long& out) {
    std::string v;
    if (!take_value(name, v)) return false;
    out = strtoll(v.c_str(), nullptr, 0);
    return true;
}

}  // namespace wb

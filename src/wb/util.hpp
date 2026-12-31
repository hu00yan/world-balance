// util.hpp — small process / filesystem / string helpers for wb.
#pragma once
#include <string>
#include <vector>

namespace wb {

std::string trim(const std::string& s);
std::vector<std::string> split_lines(const std::string& s);
bool starts_with(const std::string& s, const std::string& p);
bool ends_with(const std::string& s, const std::string& p);
std::string to_lower(std::string s);

bool read_file(const std::string& path, std::string& out);
bool write_file(const std::string& path, const std::string& data);
bool path_exists(const std::string& p);
bool is_dir(const std::string& p);
bool is_executable(const std::string& p);
bool make_dirs(const std::string& p);
bool remove_all(const std::string& p);
bool copy_tree(const std::string& src, const std::string& dst);

std::string cwd_str();
std::string home_dir();
std::string exe_path();
std::string which(const std::string& name);
std::string find_ftlc();
std::string quote_cmd(const std::vector<std::string>& argv);
std::string join_path(const std::string& a, const std::string& b);
std::string dir_name(const std::string& p);
std::string base_name(const std::string& p);
std::string abspath(const std::string& p);
std::string timestamp();
std::string json_escape(const std::string& s);
std::string mkdtemp_str(const std::string& prefix);

// Run a program (argv[0] resolved via PATH), capturing stdout+stderr as one string.
// Returns the exit code (128+signal if killed).
int run_capture(const std::vector<std::string>& argv, std::string& out,
                const std::string& cwd = "");
// Run a program with inherited stdio (for interactive/verbose steps).
int run_inherit(const std::vector<std::string>& argv, const std::string& cwd = "");

struct ArgParser {
    std::vector<std::string> args;
    size_t i = 0;
    bool has() const { return i < args.size(); }
    bool is_flag(const std::string& f) const { return i < args.size() && args[i] == f; }
    std::string next() { return i < args.size() ? args[i++] : std::string(); }
    // If args[i] is "--name", consume it and an optional/required value.
    bool take_value(const std::string& name, std::string& out);
    bool take_flag(const std::string& name);
    bool take_int(const std::string& name, long long& out);
    std::vector<std::string> rest() {
        std::vector<std::string> r(args.begin() + (long)i, args.end());
        i = args.size();
        return r;
    }
};

}  // namespace wb

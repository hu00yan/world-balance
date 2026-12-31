// paths.cpp — repository-relative locations.
#include "paths.hpp"
#include "util.hpp"

namespace wb {

const std::string& root_dir() {
    static std::string root = [] {
        std::string e = exe_path();
        if (!e.empty()) return dir_name(e);
        return cwd_str();
    }();
    return root;
}

std::string harness_dir() { return join_path(root_dir(), "harness"); }
std::string bin_dir() { return join_path(harness_dir(), "bin"); }
std::string oracle_dir() { return join_path(root_dir(), "oracle"); }
std::string covloop_dir() { return join_path(root_dir(), "covloop"); }
std::string seed_dir() { return join_path(root_dir(), "seed"); }
std::string tracesample_bin() { return join_path(bin_dir(), "tracesample"); }
std::string tracediff_bin() { return join_path(bin_dir(), "tracediff"); }
std::string target_bin() { return join_path(bin_dir(), "target"); }

}  // namespace wb

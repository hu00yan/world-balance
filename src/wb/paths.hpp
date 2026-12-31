// paths.hpp — repository-relative locations, resolved from the executable path.
#pragma once
#include <string>

namespace wb {

const std::string& root_dir();
std::string harness_dir();
std::string bin_dir();
std::string oracle_dir();
std::string covloop_dir();
std::string seed_dir();
std::string tracesample_bin();
std::string tracediff_bin();
std::string target_bin();

}  // namespace wb

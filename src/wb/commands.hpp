// commands.hpp — wb subcommand entry points.
#pragma once
#include <string>
#include <vector>

namespace wb {

int cmd_doctor(std::vector<std::string> args);
int cmd_build(std::vector<std::string> args);
int cmd_seed(std::vector<std::string> args);
int seed_from_chaosmesh(std::vector<std::string> args);
int cmd_run(std::vector<std::string> args);
int cmd_diff(std::vector<std::string> args);
int cmd_oracle(std::vector<std::string> args);
int cmd_covloop(std::vector<std::string> args);
int cmd_scan(std::vector<std::string> args);
int cmd_install(std::vector<std::string> args);
int cmd_multi(std::vector<std::string> args);
int cmd_tree(std::vector<std::string> args);

int do_build(const std::string& ftlc);
void print_usage();

}  // namespace wb

// cmd_build.cpp — `wb build` and `wb install`.
#include "commands.hpp"
#include "paths.hpp"
#include "util.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace wb {

static std::string ftlc_version_str(const std::string& ftlc) {
    std::string out;
    run_capture({ftlc, "--version"}, out);
    auto lines = split_lines(out);
    return lines.empty() ? "" : trim(lines[0]);
}

int do_build(const std::string& ftlc_in) {
    std::string ftlc = ftlc_in.empty() ? find_ftlc() : ftlc_in;
    if (ftlc.empty()) {
        fprintf(stderr,
                "world-balance: FTLC not found. Set FTLC=/path/to/ftlc or install from "
                "https://rysana.com/ftlc/\n");
        return 2;
    }
    std::string out;
    int rc = run_inherit({"make", "-C", root_dir(), "all", "FTLC=" + ftlc});
    (void)out;
    return rc;
}

int cmd_build(std::vector<std::string> args) {
    std::string ftlc;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        std::string v;
        if (ap.take_value("--ftlc", v)) ftlc = v;
        else ap.next();
    }
    return do_build(ftlc);
}

static bool skip_rel(const std::string& rel) {
    std::vector<std::string> parts;
    std::string cur;
    for (char c : rel) {
        if (c == '/') {
            parts.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    parts.push_back(cur);
    for (size_t i = 0; i < parts.size(); i++) {
        const std::string& p = parts[i];
        if (p == ".git" || p == ".wb" || p == "__pycache__" || p == ".lake" || p == "bin" ||
            p == "run_plan" || p == "results_seed.json")
            return true;
    }
    if (rel == "wb") return true;
    return false;
}

static bool install_keep(const std::string& rel) {
    // Sparse install: only the runtime that a consumer repo needs to build/run wb
    // (plus the skill and CI template when requested). Kernel/qemu/formal/deploy/docs/
    // cluster sources stay in the world-balance repository.
    static const char* keep[] = {"Makefile", "README.md", "demo.sh", ".gitignore", "src",
                                 "harness", "oracle", "covloop", "seed", "shared", "skills", "ci"};
    std::string top = rel.substr(0, rel.find('/'));
    for (const char* k : keep)
        if (top == k) return true;
    return false;
}

static void copy_repo(const std::string& src, const std::string& dst) {
    std::error_code ec;
    fs::create_directories(fs::path(dst), ec);
    for (auto it = fs::recursive_directory_iterator(
             fs::path(src), fs::directory_options::skip_permission_denied, ec);
         !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        std::string rel = fs::relative(it->path(), fs::path(src), ec).string();
        if (ec) break;
        if (skip_rel(rel) || !install_keep(rel)) {
            if (it->is_directory()) it.disable_recursion_pending();
            continue;
        }
        fs::path target = fs::path(dst) / rel;
        if (it->is_directory()) {
            fs::create_directories(target, ec);
        } else if (it->is_symlink()) {
            fs::copy_symlink(it->path(), target, ec);
        } else {
            fs::create_directories(target.parent_path(), ec);
            fs::copy_file(it->path(), target, fs::copy_options::overwrite_existing, ec);
        }
    }
}

int cmd_install(std::vector<std::string> args) {
    std::string into, dummy;
    bool with_ci = false, with_skill = false, force = false;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        if (ap.take_value("--into", into)) continue;
        if (ap.take_flag("--with-ci")) { with_ci = true; continue; }
        if (ap.take_flag("--with-skill")) { with_skill = true; continue; }
        if (ap.take_flag("--force")) { force = true; continue; }
        ap.next();
    }
    if (into.empty() || !is_dir(into)) {
        fprintf(stderr,
                "world-balance: --into must be an existing repository directory\n");
        return 2;
    }
    std::string dest_repo = abspath(into);
    std::string dest = join_path(join_path(dest_repo, "tools"), "world-balance");
    if (path_exists(dest)) {
        if (!force) {
            fprintf(stderr, "world-balance: %s already exists (use --force to overwrite)\n",
                    dest.c_str());
            return 2;
        }
        remove_all(dest);
    }
    copy_repo(root_dir(), dest);
    printf("installed -> %s\n", dest.substr(dest_repo.size() + 1).c_str());

    std::string ftlc = find_ftlc();
    if (!ftlc.empty()) {
        int rc = run_inherit({"make", "-C", dest, "all", "FTLC=" + ftlc});
        if (rc != 0) {
            fprintf(stderr, "world-balance: build in %s failed (is FTLC working?)\n", dest.c_str());
            return 1;
        }
        printf("built     -> tools/world-balance/wb\n");
    } else {
        printf("note      : FTLC not found — run `make -C tools/world-balance` before using wb\n");
    }

    if (with_skill) {
        std::string sd = join_path(join_path(join_path(dest_repo, ".agents"), "skills"), "world-balance");
        make_dirs(sd);
        std::string data;
        if (read_file(join_path(join_path(join_path(root_dir(), "skills"), "world-balance"), "SKILL.md"), data))
            write_file(join_path(sd, "SKILL.md"), data);
        printf("skill     -> .agents/skills/world-balance/SKILL.md\n");
    }
    if (with_ci) {
        std::string wf = join_path(join_path(dest_repo, ".github"), "workflows");
        make_dirs(wf);
        std::string dst = join_path(wf, "world-balance.yml");
        if (path_exists(dst) && !force) {
            fprintf(stderr, "world-balance: %s exists (use --force to overwrite)\n", dst.c_str());
            return 2;
        }
        std::string data;
        if (read_file(join_path(join_path(root_dir(), "ci"), "world-balance.yml"), data))
            write_file(dst, data);
        printf("ci        -> .github/workflows/world-balance.yml\n");
    }
    printf("\nnext:\n");
    printf("  cd %s && ./tools/world-balance/wb doctor --build\n", dest_repo.c_str());
    printf("  ./tools/world-balance/wb run --seed 7 -- ./path/to/your-binary args\n");
    (void)ftlc_version_str;
    return 0;
}

}  // namespace wb

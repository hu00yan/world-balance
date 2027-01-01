// diff_seed_hash.cpp — differential check: Lean model vs the C++ seed twin
// (ported from formal/diff_seed_hash.py). Compares the Lean `seedhash`
// executable against seed/bin/seed_twin on every text seed in the repository
// and on a deterministic generated/mutated corpus; both the canonical text
// (`show`) and the FNV-1a hash (`hash`) must match byte for byte.
#include "../tools/wb_util.hpp"
#include <cstdio>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() {
    std::string d = exe_dir();  // formal/bin
    return dir_name(dir_name(d));
}

std::string twin_path(const std::string& root) {
    std::string p = root + "/seed/bin/seed_twin";
    if (path_exists(p)) return p;
    return root + "/seed/bin/seed_twin";
}

int check_file(const std::string& root, const std::string& path, const std::string& label,
               std::string& out_note) {
    // returns 1 = agrees, 0 = mismatch, -1 = not a detsim-seed document
    std::string text;
    if (!read_file(path, text)) return -1;
    std::string twin = twin_path(root);
    std::string h, sh;
    int rc = run_capture({twin, "hash", path}, h);
    if (rc != 0) return -1;
    h = trim(h);
    run_capture({twin, "show", path}, sh);
    std::string lean_bin = root + "/formal/.lake/build/bin/seedhash";
    std::string lean_hash, lean_text;
    if (run_capture({lean_bin, "hash", path}, lean_hash) != 0) {
        out_note = "seedhash hash failed";
        return 0;
    }
    run_capture({lean_bin, "show", path}, lean_text);
    lean_hash = trim(lean_hash);
    if (h != lean_hash || sh != lean_text) {
        std::printf("MISMATCH %s\n  twin hash=%s\n  lean hash=%s\n", label.c_str(), h.c_str(),
                    lean_hash.c_str());
        if (sh != lean_text) {
            std::printf("  canonical text differs:\n--- twin ---\n%s--- lean ---\n%s\n", sh.c_str(),
                        lean_text.c_str());
        }
        return 0;
    }
    return 1;
}

}  // namespace

int main() {
    std::string root = root_dir();
    std::string lean_bin = root + "/formal/.lake/build/bin/seedhash";
    if (!path_exists(lean_bin)) {
        std::printf("missing %s — run `lake build seedhash` first\n", lean_bin.c_str());
        return 1;
    }
    std::vector<std::string> files;
    for (const char* sub : {"seed/examples", "oracle/seeds", "harness/tests/seeds"}) {
        std::string d = root + "/" + sub;
        if (!is_dir(d)) continue;
        for (auto& n : list_dir(d, ".seed")) files.push_back(d + "/" + n);
    }
    int ok = 0, bad = 0;
    std::vector<std::string> bases;
    for (auto& p : files) {
        std::string note;
        int r = check_file(root, p, p.substr(root.size() + 1), note);
        if (r < 0) continue;
        if (r) {
            ok++;
            bases.push_back(p);
        } else bad++;
    }
    if (bases.empty()) {
        std::printf("no readable seed files\n");
        return 1;
    }
    std::string tmp = "/tmp/wb-seedhash-" + std::to_string((long long)getpid());
    make_dirs(tmp);
    std::string out = tmp + "/t.seed";
    std::string twin = twin_path(root);
    for (int i = 0; i < 150; i++) {
        std::string src = bases[(size_t)i % bases.size()];
        if (i % 2) {
            std::string o;
            run_capture({twin, "mutate", src, "--rng", std::to_string(i), "--out", out}, o);
        } else {
            std::string o;
            run_capture({twin, "save", src, out}, o);
        }
        std::string note;
        int r = check_file(root, out, "fuzz#" + std::to_string(i) + " (" + base_name(src) + ")", note);
        if (r == 1) ok++;
        else if (r == 0) bad++;
    }
    for (int i = 0; i < 40; i++) {
        Rng rng(1000 + (u64)i);
        std::string hex;
        char b[8];
        for (int j = 0; j < 16; j++) {
            std::snprintf(b, sizeof b, "%02x", (unsigned)(rng.next() & 0xff));
            hex += b;
        }
        std::string dump;
        run_capture({twin, "frombytes", hex}, dump);
        write_file(out, dump);
        std::string note;
        int r = check_file(root, out, "frombytes#" + std::to_string(i), note);
        if (r == 1) ok++;
        else if (r == 0) bad++;
    }
    std::printf("diff_seed_hash: %d agree, %d mismatch\n", ok, bad);
    return bad == 0 ? 0 : 1;
}

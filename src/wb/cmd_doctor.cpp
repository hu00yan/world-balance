// cmd_doctor.cpp — `wb doctor`: environment checks + a real trace self-test.
#include "commands.hpp"
#include "paths.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <string>
#include <sys/utsname.h>
#include <vector>

namespace wb {

struct Check {
    std::string name;
    bool ok;
    std::string detail;
    bool fatal;
};

static void add_check(std::vector<Check>& checks, const std::string& name, bool ok,
                      const std::string& detail, bool fatal = true) {
    checks.push_back({name, ok, detail, fatal});
}

static std::string uname_machine() {
    struct utsname u;
    if (uname(&u) == 0) return std::string(u.sysname) + "/" + u.machine;
    return "unknown";
}

static bool is_linux_x86() {
    struct utsname u;
    if (uname(&u) != 0) return false;
    return std::string(u.sysname) == "Linux" &&
           (std::string(u.machine) == "x86_64" || std::string(u.machine) == "amd64");
}

int cmd_doctor(std::vector<std::string> args) {
    bool want_build = false, want_json = false;
    ArgParser ap;
    ap.args = args;
    while (ap.has()) {
        if (ap.take_flag("--build")) want_build = true;
        else if (ap.take_flag("--json")) want_json = true;
        else ap.next();
    }
    std::vector<Check> checks;
    add_check(checks, "runtime", true, "C++23 / FTLC single binary");
    bool linux_x86 = is_linux_x86();
    std::string plat = uname_machine();
    add_check(checks, "platform", linux_x86,
              linux_x86 ? plat
                        : plat + "  (the ptrace tracer is Linux x86_64 only; seed tooling works here; "
                                 "arm64 determinism runs through the kernel route, docs/arm64-port.md)");

    std::string ftlc = find_ftlc();
    std::string fver;
    if (!ftlc.empty()) {
        std::string out;
        run_capture({ftlc, "--version"}, out);
        auto l = split_lines(out);
        fver = l.empty() ? "" : trim(l[0]);
    }
    add_check(checks, "ftlc", !ftlc.empty(),
              !ftlc.empty() ? ftlc + " — " + fver
                            : "not found (set FTLC=/path/to/ftlc; releases: https://rysana.com/ftlc/)",
              false);

    if (want_build && linux_x86) {
        int rc = do_build(ftlc);
        add_check(checks, "build", rc == 0,
                  rc == 0 ? "built wb, harness, oracle and covloop binaries" : "make failed");
    }

    bool have_harness = is_executable(tracesample_bin()) && is_executable(tracediff_bin()) &&
                        is_executable(target_bin());
    add_check(checks, "harness binaries", have_harness,
              have_harness ? "harness/bin/{tracesample,tracediff,target,...}"
                           : "missing — run: wb build");

    std::string oracle_bin = join_path(join_path(oracle_dir(), "bin"), "kvd2i_m0");
    add_check(checks, "oracle workload", is_executable(oracle_bin),
              is_executable(oracle_bin) ? oracle_bin.substr(root_dir().size() + 1)
                                        : "not built — run: wb build",
              false);
    std::string cov_bin = join_path(join_path(covloop_dir(), "bin"), "kvd3");
    add_check(checks, "covloop workload", is_executable(cov_bin),
              is_executable(cov_bin) ? cov_bin.substr(root_dir().size() + 1)
                                     : "not built — run: wb build",
              false);

    bool trace_ok = false;
    std::string trace_detail = "skipped (harness not built)";
    if (linux_x86 && have_harness) {
        std::string td = mkdtemp_str("/tmp/wb-doctor-");
        std::string seedfile = join_path(td, "seed.seed");
        Seed s;
        s.seed = 1;
        s.save(seedfile);
        std::string t1 = join_path(td, "t1.trace"), t2 = join_path(td, "t2.trace");
        std::string detail;
        bool ok_all = true;
        for (int i = 1; i <= 2; i++) {
            std::string rdir = join_path(td, "r" + std::to_string(i));
            make_dirs(rdir);
            std::string tr = (i == 1) ? t1 : t2;
            std::string out;
            run_capture({tracesample_bin(), "--trace", tr, "--seedfile", seedfile, "--quiet", "--",
                         target_bin(), "transact", "d.bin", "3"},
                        out, rdir);
            if (!path_exists(tr)) {
                ok_all = false;
                detail = out.substr(0, 200);
            }
        }
        if (ok_all) {
            std::string dout;
            int rc = run_capture({tracediff_bin(), t1, t2}, dout);
            trace_ok = (rc == 0);
            auto l = split_lines(dout);
            trace_detail = l.empty() ? ("exit " + std::to_string(rc)) : trim(l[0]);
        } else {
            trace_detail = "tracesample failed: " + detail;
        }
        remove_all(td);
    }
    add_check(checks, "ptrace trace self-test", trace_ok, trace_detail);

    std::string qemu;
    const char* wb_qemu = getenv("WB_QEMU");
    std::vector<std::string> qcand;
    if (wb_qemu && *wb_qemu) qcand.push_back(wb_qemu);
    std::string wq = which("qemu-system-x86_64");
    if (!wq.empty()) qcand.push_back(wq);
    qcand.push_back(join_path(home_dir(), "qemu-8.2.2/build/qemu-system-x86_64"));
    for (auto& c : qcand)
        if (is_executable(c)) {
            qemu = c;
            break;
        }
    if (!qemu.empty()) {
        std::string qout;
        run_capture({qemu, "--version"}, qout);
        auto l = split_lines(qout);
        std::string qv = l.empty() ? "unknown version" : trim(l[0]);
        add_check(checks, "qemu (optional, VM snapshot)", true,
                  qemu + " — " + qv +
                      "; time travel needs the patched 8.2.2 build (qemu/snapshot-time-travel.md)",
                  false);
    } else {
        add_check(checks, "qemu (optional, VM snapshot)", false,
                  "not found — only needed for VM snapshot/time-travel (qemu/snapshot-time-travel.md)",
                  false);
    }

    bool btf = path_exists("/sys/kernel/btf/vmlinux");
    bool tracefs = is_dir("/sys/kernel/tracing") || is_dir("/sys/kernel/debug/tracing");
    bool sched_ext = path_exists("/sys/kernel/sched_ext");
    bool kcov = path_exists("/sys/kernel/debug/kcov");
    std::string caps = std::string("btf=") + (btf ? "yes" : "no") +
                       " tracefs=" + (tracefs ? "yes" : "no") +
                       " sched_ext=" + (sched_ext ? "yes" : "no") +
                       " kcov=" + (kcov ? "yes" : "no");
    add_check(checks, "kernel caps (advanced, optional)", true,
              caps + "  — vDSO/RNG patches, sched_ext and eBPF need the kernel work in kernel/",
              false);

    bool any_fatal_fail = false;
    for (auto& c : checks)
        if (c.fatal && !c.ok) any_fatal_fail = true;
    if (want_json) {
        std::ostringstream js;
        js << "{\"checks\": [";
        for (size_t i = 0; i < checks.size(); i++) {
            if (i) js << ",";
            js << "\n  {\"name\": \"" << json_escape(checks[i].name) << "\", \"ok\": "
               << (checks[i].ok ? "true" : "false") << ", \"detail\": \""
               << json_escape(checks[i].detail) << "\"}";
        }
        js << "\n]}\n";
        printf("%s", js.str().c_str());
    } else {
        for (auto& c : checks) {
            const char* tag = c.ok ? "OK  " : (c.fatal ? "FAIL" : "WARN");
            printf("[%s] %-32s %s\n", tag, c.name.c_str(), c.detail.c_str());
        }
        printf("\n%s\n", any_fatal_fail
                             ? "doctor: NOT READY — fix the FAIL lines above"
                             : "doctor: READY — run `wb run --seed 7 -- ./your-binary args`");
    }
    return any_fatal_fail ? 1 : 0;
}

}  // namespace wb

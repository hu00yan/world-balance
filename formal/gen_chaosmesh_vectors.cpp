// gen_chaosmesh_vectors.cpp — generate and check the Chaos Mesh compiler
// refinement vectors (N-13), ported from formal/gen_chaosmesh_vectors.py.
// For every case it writes a Chaos Mesh CR YAML, runs the FTLC-built
// `wb seed from-chaosmesh`, and records the outcome next to the parsed-CR
// input record. `--check` regenerates and diffs against the checked-in files.
#include "../tools/wb_util.hpp"
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

using namespace wbu;

namespace {

std::string root_dir() { return dir_name(dir_name(exe_dir())); }

std::string pct(const std::string& s) {
    std::string out;
    char b[8];
    for (unsigned char c : s) {
        if (c < 0x20 || c == '%') {
            std::snprintf(b, sizeof b, "%%%02X", c);
            out += b;
        } else out.push_back((char)c);
    }
    return out;
}

std::string opt(const std::optional<std::string>& v) { return v ? "=" + pct(*v) : "-"; }
std::string flag(bool b) { return b ? "1" : "0"; }
std::string s_or_empty(const std::optional<std::string>& v) { return v ? pct(*v) : ""; }
std::string case_id(int i) {
    char b[16];
    std::snprintf(b, sizeof b, "v%03d", i);
    return b;
}

struct Case {
    std::optional<std::string> kind;
    std::optional<std::string> action, errno_v, percent, path, at, until, seed, duration, grace, offset;
    bool has_methods = false;
    bool methods_is_list = true;
    std::vector<std::string> methods;
    std::string methods_str;
    bool has_loss = false;
    bool loss_is_map = true;
    bool loss_map_empty = false;
    std::optional<std::string> loss_loss, loss_corr;
    std::string loss_scalar;
    bool has_delay = false;
    bool delay_empty = false;
    std::optional<std::string> delay_lat, delay_jit, delay_reorder;
    std::optional<std::string> direction;
    bool target = false;
    bool has_clockids = false;
    std::vector<std::string> clockIds;
    bool spec = true;
};

Case io() {
    Case c;
    c.kind = "IOChaos";
    return c;
}
Case net() {
    Case c;
    c.kind = "NetworkChaos";
    return c;
}
Case timec() {
    Case c;
    c.kind = "TimeChaos";
    return c;
}
Case pod() {
    Case c;
    c.kind = "PodChaos";
    return c;
}

std::string q(const std::string& v) { return "\"" + v + "\""; }

void write_yaml(const Case& c, const std::string& path) {
    std::vector<std::string> lines = {"apiVersion: chaos-mesh.org/v1alpha1"};
    if (c.kind) lines.push_back("kind: " + *c.kind);
    std::vector<std::pair<std::string, std::string>> ann;
    if (c.at) ann.push_back({"wb.dev/at", *c.at});
    if (c.until) ann.push_back({"wb.dev/until", *c.until});
    if (c.seed) ann.push_back({"wb.dev/seed", *c.seed});
    lines.push_back("metadata:");
    lines.push_back("  name: vtest");
    if (!ann.empty()) {
        lines.push_back("  annotations:");
        for (auto& kv : ann) lines.push_back("    " + kv.first + ": " + q(kv.second));
    }
    if (!c.spec) {
        std::string out;
        for (auto& l : lines) out += l + "\n";
        write_file(path, out);
        return;
    }
    std::vector<std::string> spec;
    std::string k = c.kind ? *c.kind : "";
    if (k == "IOChaos") {
        if (c.action) spec.push_back("  action: " + *c.action);
        if (c.errno_v) spec.push_back("  errno: " + q(*c.errno_v));
        if (c.has_methods) {
            if (c.methods_is_list) {
                std::string s = "  methods: [";
                for (size_t i = 0; i < c.methods.size(); i++) {
                    if (i) s += ", ";
                    s += c.methods[i];
                }
                s += "]";
                spec.push_back(s);
            } else spec.push_back("  methods: " + c.methods_str);
        }
        if (c.percent) spec.push_back("  percent: " + q(*c.percent));
        if (c.path) spec.push_back("  path: " + q(*c.path));
    } else if (k == "NetworkChaos") {
        if (c.action) spec.push_back("  action: " + *c.action);
        if (c.direction) spec.push_back("  direction: " + *c.direction);
        if (c.target) spec.push_back("  target: some-pod");
        if (c.has_loss) {
            if (c.loss_is_map) {
                spec.push_back("  loss:");
                if (c.loss_map_empty) {
                    spec.push_back("    correlation: " + q("0"));
                } else {
                    if (c.loss_loss) spec.push_back("    loss: " + q(*c.loss_loss));
                    if (c.loss_corr) spec.push_back("    correlation: " + q(*c.loss_corr));
                }
            } else {
                spec.push_back("  loss: " + q(c.loss_scalar));
            }
        }
        if (c.has_delay) {
            spec.push_back("  delay:");
            if (c.delay_empty) {
                spec.push_back("    jitter: " + q("0ms"));
            } else {
                if (c.delay_lat) spec.push_back("    latency: " + q(*c.delay_lat));
                if (c.delay_jit) spec.push_back("    jitter: " + q(*c.delay_jit));
                if (c.delay_reorder) spec.push_back("    reorder: " + q(*c.delay_reorder));
            }
        }
    } else if (k == "TimeChaos") {
        if (c.offset) spec.push_back("  timeOffset: " + q(*c.offset));
        if (c.has_clockids) {
            std::string s = "  clockIds: [";
            for (size_t i = 0; i < c.clockIds.size(); i++) {
                if (i) s += ", ";
                s += c.clockIds[i];
            }
            s += "]";
            spec.push_back(s);
        }
    } else if (k == "PodChaos") {
        if (c.action) spec.push_back("  action: " + *c.action);
        if (c.grace) spec.push_back("  gracePeriod: " + q(*c.grace));
    } else {
        spec.push_back("  action: fault");
    }
    if (c.duration) spec.push_back("  duration: " + q(*c.duration));
    if (spec.empty()) spec.push_back("  mode: one");
    lines.push_back("spec:");
    for (auto& s : spec) lines.push_back(s);
    std::string out;
    for (auto& l : lines) out += l + "\n";
    write_file(path, out);
}

std::vector<Case> all_cases() {
    std::vector<Case> cs;
    // --- golden examples ---
    {
        Case c = io();
        c.action = "fault"; c.errno_v = "5"; c.has_methods = true; c.methods = {"write", "fsync"};
        c.percent = "100"; c.at = "10"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.action = "fault"; c.errno_v = "5"; c.has_methods = true; c.methods = {"write", "fsync"};
        c.percent = "50";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = "90ms"; c.at = "4"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_loss = "25"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = timec();
        c.offset = "2h45m"; c.has_clockids = true; c.clockIds = {"CLOCK_REALTIME"}; c.at = "12";
        c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-kill"; c.grace = "0"; c.at = "25";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6"; c.until = "12"; c.duration = "30s";
        cs.push_back(c);
    }
    // --- IOChaos ---
    for (std::string act : {"latency", "attrOverride", "mistake", "invalid", ""}) {
        Case c = io();
        c.action = act; c.errno_v = "5"; c.has_methods = true; c.methods = {"write"}; c.percent = "100";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.has_methods = true; c.methods = {"write"};
        cs.push_back(c);
    }
    for (std::string err : {"0", "-1", "abc", "0x10", "010", ""}) {
        Case c = io();
        c.errno_v = err; c.has_methods = true; c.methods = {"write"}; c.percent = "100";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.has_methods = true; c.methods = {"write"}; c.percent = "100";
        cs.push_back(c);
    }
    for (std::vector<std::string> meth : std::vector<std::vector<std::string>>{
             {"write"}, {"fsync"}, {"open"}, {"read"},
             {"write", "fsync", "open", "read"}, {"mmap"}, {"write", "mmap"}, {}}) {
        Case c = io();
        c.errno_v = "5";
        c.has_methods = true;
        if (meth.empty()) {
            c.methods = {};
            c.methods_is_list = true;
        } else c.methods = meth;
        c.percent = "100";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.has_methods = true; c.methods_is_list = false; c.methods_str = "write";
        c.percent = "100";
        cs.push_back(c);
    }
    for (std::string pc : {"100", "50", "0", "101", "-1", "abc", ""}) {
        Case c = io();
        c.errno_v = "5"; c.percent = pc;
        cs.push_back(c);
    }
    for (std::string p : {"/data/x", "/a b", "/a\tb", "", "/x/y/z"}) {
        Case c = io();
        c.errno_v = "5"; c.path = p;
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.action = "fault"; c.percent = "50"; c.has_methods = true;
        c.methods = {"write", "open", "mmap"}; c.path = "/data/p"; c.duration = "30s";
        cs.push_back(c);
    }
    for (std::string at : {"0", "10", "abc", "-1", "0x10"}) {
        Case c = io();
        c.errno_v = "5"; c.at = at;
        cs.push_back(c);
    }
    for (std::string u : {"12", "0", "abc", "-3"}) {
        Case c = io();
        c.errno_v = "5"; c.until = u;
        cs.push_back(c);
    }
    for (std::string sd : {"7", "abc", "-2"}) {
        Case c = io();
        c.errno_v = "5"; c.seed = sd;
        cs.push_back(c);
    }
    // --- NetworkChaos ---
    for (std::string act : {"partition", "duplicate", "corrupt", "bandwidth", "invalid"}) {
        Case c = net();
        c.action = act; c.has_loss = true; c.loss_loss = "25"; c.has_delay = true; c.delay_lat = "90ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.has_loss = true; c.loss_loss = "25";
        cs.push_back(c);
    }
    for (std::string v : {"0", "25", "100", "101", "-1", "abc", ""}) {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_loss = v;
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_map_empty = true;
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_is_map = false; c.loss_scalar = "25";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_loss = "25"; c.loss_corr = "0";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.has_loss = true; c.loss_loss = "25"; c.loss_corr = "5";
        cs.push_back(c);
    }
    for (std::string lat : {"90ms", "2h45m", "1.5s", "300us", "0s", "", "abc", "-5ms", "3000000ns",
                            "100us", "1.5h", "+5ms"}) {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = lat;
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_jit = "0ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = "90ms"; c.delay_jit = "5ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = "90ms"; c.delay_jit = "0ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = "90ms"; c.delay_reorder = "true";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.has_delay = true; c.delay_lat = "90ms"; c.delay_reorder = "";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.direction = "from"; c.has_delay = true; c.delay_lat = "90ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.target = true; c.has_delay = true; c.delay_lat = "90ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "delay"; c.duration = "30s"; c.has_delay = true; c.delay_lat = "90ms";
        cs.push_back(c);
    }
    {
        Case c = net();
        c.action = "loss"; c.at = "4"; c.has_loss = true; c.loss_loss = "100";
        cs.push_back(c);
    }
    // --- TimeChaos ---
    for (std::string off : {"10s", "2h45m", "500ms", "0s", "", "abc", "-10s", "100us", "3000000ns",
                            "1.5h", "+5s", "2h45m10ms", "1h30m"}) {
        Case c = timec();
        c.offset = off;
        cs.push_back(c);
    }
    cs.push_back(timec());
    for (std::vector<std::string> ids : std::vector<std::vector<std::string>>{
             {"CLOCK_REALTIME"}, {"CLOCK_REALTIME", "CLOCK_MONOTONIC"}, {"CLOCK_BOOTTIME"},
             {"CLOCK_REALTIME", "CLOCK_BOOTTIME"}}) {
        Case c = timec();
        c.offset = "10s"; c.has_clockids = true; c.clockIds = ids;
        cs.push_back(c);
    }
    {
        Case c = timec();
        c.offset = "10s"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = timec();
        c.offset = "10s"; c.at = "12";
        cs.push_back(c);
    }
    // --- PodChaos ---
    for (std::string act : {"pod-kill", "container-kill", "pod-failure", "invalid", ""}) {
        Case c = pod();
        c.action = act; c.at = "3";
        if (act == "pod-failure") c.until = "12";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.at = "3";
        cs.push_back(c);
    }
    for (std::string g : {"0", "5", "-1", "abc"}) {
        Case c = pod();
        c.action = "pod-kill"; c.grace = g; c.at = "3";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6"; c.until = "0";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6"; c.until = "abc";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6"; c.until = "-1";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-failure"; c.at = "6"; c.until = "12"; c.duration = "30s";
        cs.push_back(c);
    }
    {
        Case c = pod();
        c.action = "pod-kill"; c.at = "25"; c.duration = "30s";
        cs.push_back(c);
    }
    // --- top-level shape / annotations / kinds ---
    for (std::string k : {"StressChaos", "IOChaosX", "iochaos"}) {
        Case c;
        c.kind = k; c.at = "5";
        cs.push_back(c);
    }
    {
        Case c;
        c.at = "5";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.at = "5"; c.spec = false;
        cs.push_back(c);
    }
    for (std::string at : {"abc", "-1", ""}) {
        Case c = io();
        c.errno_v = "5"; c.at = at;
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.until = "abc";
        cs.push_back(c);
    }
    {
        Case c = io();
        c.errno_v = "5"; c.seed = "abc";
        cs.push_back(c);
    }
    return cs;
}

std::pair<std::string, std::string> run_wb(const std::string& wb, const std::string& ypath) {
    std::string out;
    int rc = run_capture({wb, "seed", "from-chaosmesh", ypath}, out);
    if (rc == 0) {
        auto p = out.find("# hash=");
        if (p == std::string::npos) {
            std::printf("no hash in wb output\n");
            std::exit(1);
        }
        return {"ok", out.substr(p + 7, 16)};
    }
    if (rc == 2) {
        // run_capture merges stderr into out
        std::vector<std::string> errlines;
        for (auto& l : split_lines(out)) {
            if (starts_with(l, "world-balance:")) errlines.push_back(l);
        }
        if (errlines.empty()) {
            std::printf("no world-balance error line\n");
            std::exit(1);
        }
        std::string last = errlines.back();
        auto r = last.find(" refused: ");
        if (r != std::string::npos) return {"refused", last.substr(r + 10)};
        std::string prefix = "world-balance: " + ypath + ": ";
        if (starts_with(last, prefix)) return {"refused", last.substr(prefix.size())};
        std::printf("unexpected error format: %s\n", last.c_str());
        std::exit(1);
    }
    std::printf("unexpected rc %d: %s\n", rc, out.c_str());
    std::exit(1);
}

std::string join_pct_list(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); i++) {
        if (i) s += ",";
        s += pct(v[i]);
    }
    return s;
}

std::string record(int i, const Case& c, const std::string& exp_kind, const std::string& exp_val) {
    std::string kind = c.kind ? *c.kind : "";
    bool io = kind == "IOChaos", nk = kind == "NetworkChaos", tk = kind == "TimeChaos",
         pk = kind == "PodChaos";
    std::optional<std::string> io_action = io ? (c.action ? c.action : std::optional<std::string>("fault"))
                                              : std::optional<std::string>("fault");
    std::optional<std::string> net_action = nk ? (c.action ? c.action : std::optional<std::string>("delay"))
                                               : std::optional<std::string>("delay");
    std::optional<std::string> time_offset = tk ? (c.offset ? c.offset : std::optional<std::string>(""))
                                                : std::optional<std::string>("");
    std::optional<std::string> pod_action = pk ? (c.action ? c.action : std::optional<std::string>("pod-kill"))
                                               : std::optional<std::string>("pod-kill");
    std::optional<std::string> pod_grace = pk ? c.grace : std::nullopt;
    std::optional<std::string> io_errno = io ? c.errno_v : std::nullopt;
    std::optional<std::string> io_percent = io ? c.percent : std::nullopt;
    std::optional<std::string> io_path = io ? c.path : std::nullopt;
    bool io_methods_present = io && c.has_methods;
    bool io_methods_list = c.has_methods && c.methods_is_list;
    std::vector<std::string> io_methods = (io && c.has_methods && c.methods_is_list) ? c.methods
                                                                                    : std::vector<std::string>{};
    std::optional<std::string> net_loss = std::nullopt, net_loss_corr = std::nullopt;
    bool net_loss_present = false;
    if (nk && c.has_loss) {
        net_loss_present = true;
        if (c.loss_is_map) {
            net_loss = c.loss_loss;
            net_loss_corr = c.loss_corr;
        }
    }
    std::optional<std::string> net_lat = std::nullopt, net_jit = std::nullopt, net_reo = std::nullopt;
    bool net_delay_present = false;
    if (nk && c.has_delay) {
        net_delay_present = true;
        if (!c.delay_empty) {
            net_lat = c.delay_lat;
            net_jit = c.delay_jit;
            net_reo = c.delay_reorder;
        }
    }
    std::optional<std::string> net_direction = nk ? (c.direction ? c.direction : std::optional<std::string>("to"))
                                                  : std::optional<std::string>("to");
    bool net_target = c.target && nk;
    bool time_ids_present = tk && c.has_clockids;
    std::vector<std::string> time_ids = (tk && c.has_clockids) ? c.clockIds : std::vector<std::string>{};
    bool dur_present = c.duration.has_value();
    std::vector<std::string> f;
    f.push_back(case_id(i));
    f.push_back(pct(kind));
    f.push_back(opt(c.at));
    f.push_back(opt(c.until));
    f.push_back(opt(c.seed));
    f.push_back(flag(c.spec));
    f.push_back("-");  // mode is always absent
    f.push_back(s_or_empty(io_action));
    f.push_back(opt(io_errno));
    f.push_back(flag(io_methods_present));
    f.push_back(flag(io_methods_list));
    f.push_back(join_pct_list(io_methods));
    f.push_back(opt(io_percent));
    f.push_back(opt(io_path));
    f.push_back(s_or_empty(net_action));
    f.push_back(flag(net_loss_present));
    f.push_back(opt(net_loss));
    f.push_back(opt(net_loss_corr));
    f.push_back(flag(net_delay_present));
    f.push_back(opt(net_lat));
    f.push_back(opt(net_jit));
    f.push_back(opt(net_reo));
    f.push_back(s_or_empty(net_direction));
    f.push_back(flag(net_target));
    f.push_back(s_or_empty(time_offset));
    f.push_back(flag(time_ids_present));
    f.push_back(join_pct_list(time_ids));
    f.push_back(s_or_empty(pod_action));
    f.push_back(opt(pod_grace));
    f.push_back(flag(dur_present));
    f.push_back(pct(exp_kind));
    f.push_back(pct(exp_val));
    std::string out;
    for (size_t j = 0; j < f.size(); j++) {
        if (j) out += "\t";
        out += f[j];
    }
    return out;
}

std::string lean_string(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        if (c == '\\') out += "\\\\";
        else if (c == '"') out += "\\\"";
        else if (c == '\n') out += "\\n";
        else if (c == '\t') out += "\\t";
        else out.push_back(c);
    }
    out += "\"";
    return out;
}

std::string lean_file(const std::string& data) {
    return "import ChaosVectorCheck\n\n"
           "/-! Generated by formal/gen_chaosmesh_vectors.cpp — do not edit by hand.\n"
           "    Refines the Lean Chaos Mesh decision model against the real `wb seed\n"
           "    from-chaosmesh` on generated CRs (see formal/README.md, N-13). -/\n\n"
           "namespace DetsimChaos\n\n"
           "def chaosVectorsData : String :=\n  " + lean_string(data) + "\n\n"
           "theorem chaos_vectors_ok : checkVectors chaosVectorsData = true := by\n"
           "  native_decide\n\n"
           "end DetsimChaos\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::string root = root_dir();
    std::string wb = root + "/wb";
    bool check = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--check") check = true;
        else if (a == "--wb" && i + 1 < argc) wb = argv[++i];
    }
    if (!path_exists(wb)) {
        std::printf("wb binary not found: %s\n", wb.c_str());
        return 1;
    }
    std::string td = "/tmp/wb-chaos-vec-" + std::to_string((long long)getpid());
    make_dirs(td);
    auto cases = all_cases();
    std::string data;
    for (size_t i = 0; i < cases.size(); i++) {
        std::string ypath = td + "/" + case_id((int)i) + ".yaml";
        write_yaml(cases[i], ypath);
        auto [kind, val] = run_wb(wb, ypath);
        data += record((int)i, cases[i], kind, val);
        data += "\n";
    }
    std::string txt_path = root + "/formal/chaosmesh_vectors.txt";
    std::string lean_path = root + "/formal/ChaosVectors.lean";
    if (check) {
        bool ok = true;
        std::string cur;
        if (!read_file(txt_path, cur) || cur != data) {
            std::printf("MISMATCH: %s\n", txt_path.c_str());
            ok = false;
        }
        if (!read_file(lean_path, cur) || cur != lean_file(data)) {
            std::printf("MISMATCH: %s\n", lean_path.c_str());
            ok = false;
        }
        if (!ok) return 1;
        int nlines = 0;
        for (auto& l : split_lines(data))
            if (!l.empty()) nlines++;
        std::printf("chaosmesh vectors: in sync with wb (%d cases)\n", nlines);
        return 0;
    }
    write_file(txt_path, data);
    write_file(lean_path, lean_file(data));
    int nlines = 0;
    for (auto& l : split_lines(data))
        if (!l.empty()) nlines++;
    std::printf("wrote %s and %s (%d cases)\n", txt_path.c_str(), lean_path.c_str(), nlines);
    return 0;
}

// chaosmesh.cpp — `wb seed from-chaosmesh`: compile a Chaos Mesh CR into a detsim-seed v1 file.
//
// A Chaos Mesh experiment is time-indexed (duration, wall clock, live pod); a detsim-seed is
// sequence-indexed (`at=<syscall sequence>`). The anchor comes from the annotation `wb.dev/at`
// (default 1 = from the first syscall). Anything the v1 seed cannot express exactly is refused:
// a silently weakened fault (50 % of calls -> every call) is worse than no seed at all.
#include "commands.hpp"
#include "seed.hpp"
#include "util.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace wb {
namespace {

struct YNode {
    enum Kind { SCALAR, MAP, LIST } kind = SCALAR;
    std::string scalar;
    std::map<std::string, YNode> map;
    std::vector<YNode> list;

    const YNode* get(const std::string& k) const {
        auto it = map.find(k);
        return it == map.end() ? nullptr : &it->second;
    }
    std::string str(const std::string& k, const std::string& def = "") const {
        const YNode* n = get(k);
        return n && n->kind == SCALAR ? n->scalar : def;
    }
    bool has(const std::string& k) const { return get(k) != nullptr; }
};

struct YLine {
    int indent;
    std::string text;
};

std::string yaml_unquote(const std::string& v) {
    std::string s = trim(v);
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') ||
                          (s.front() == '\'' && s.back() == '\'')))
        return s.substr(1, s.size() - 2);
    return s;
}

std::string yaml_strip_comment(const std::string& line) {
    bool sq = false, dq = false;
    for (size_t i = 0; i < line.size(); i++) {
        char c = line[i];
        if (c == '\'' && !dq) sq = !sq;
        else if (c == '"' && !sq) dq = !dq;
        else if (c == '#' && !sq && !dq && (i == 0 || line[i - 1] == ' ' || line[i - 1] == '\t'))
            return line.substr(0, i);
    }
    return line;
}

YNode yaml_flow_list(const std::string& body) {
    YNode n;
    n.kind = YNode::LIST;
    std::string cur;
    bool sq = false, dq = false;
    for (char c : body) {
        if (c == '\'' && !dq) sq = !sq;
        else if (c == '"' && !sq) dq = !dq;
        if (c == ',' && !sq && !dq) {
            std::string v = yaml_unquote(cur);
            if (!v.empty()) {
                YNode s;
                s.scalar = v;
                n.list.push_back(s);
            }
            cur.clear();
        } else {
            cur.push_back(c);
        }
    }
    std::string v = yaml_unquote(cur);
    if (!v.empty()) {
        YNode s;
        s.scalar = v;
        n.list.push_back(s);
    }
    return n;
}

YNode yaml_scalar(const std::string& v) {
    std::string s = trim(v);
    if (s.size() >= 2 && s.front() == '[' && s.back() == ']')
        return yaml_flow_list(s.substr(1, s.size() - 2));
    YNode n;
    n.scalar = yaml_unquote(s);
    return n;
}

void yaml_parse_into(YNode& node, const std::vector<YLine>& L, size_t& i, int indent,
                     std::string& err) {
    if (i >= L.size()) return;
    bool is_list = L[i].text[0] == '-' && (L[i].text.size() == 1 || L[i].text[1] == ' ');
    if (is_list) {
        node.kind = YNode::LIST;
        while (i < L.size() && L[i].indent == indent && L[i].text[0] == '-' &&
               (L[i].text.size() == 1 || L[i].text[1] == ' ')) {
            std::string rest = trim(L[i].text.substr(1));
            i++;
            if (rest.empty()) {
                size_t j = i;
                while (j < L.size() && L[j].indent <= indent) j++;
                if (j >= L.size() || L[j].indent <= indent) {
                    YNode empty;
                    node.list.push_back(empty);
                } else {
                    int child = L[j].indent;
                    size_t k = i;
                    YNode sub;
                    yaml_parse_into(sub, L, k, child, err);
                    node.list.push_back(sub);
                    i = k;
                }
            } else {
                node.list.push_back(yaml_scalar(rest));
            }
            if (!err.empty()) return;
        }
        return;
    }
    node.kind = YNode::MAP;
    while (i < L.size() && L[i].indent == indent) {
        const std::string& text = L[i].text;
        size_t colon = text.find(':');
        if (colon == std::string::npos) {
            err = "expected key: value, got '" + text + "'";
            return;
        }
        std::string key = yaml_unquote(text.substr(0, colon));
        std::string val = trim(text.substr(colon + 1));
        i++;
        if (val.empty()) {
            size_t j = i;
            while (j < L.size() && L[j].indent <= indent) j++;
            if (j < L.size() && L[j].indent > indent) {
                int child = L[j].indent;
                YNode sub;
                yaml_parse_into(sub, L, i, child, err);
                if (!err.empty()) return;
                node.map[key] = sub;
            } else {
                YNode empty;
                node.map[key] = empty;
            }
        } else {
            node.map[key] = yaml_scalar(val);
        }
    }
}

YNode yaml_parse(const std::string& text, std::string& err) {
    std::vector<YLine> L;
    for (const std::string& raw : split_lines(text)) {
        std::string line = yaml_strip_comment(raw);
        if (trim(line).empty()) continue;
        std::string t = trim(line);
        if (t == "---" || t == "...") continue;
        int indent = 0;
        for (char c : line) {
            if (c == ' ') indent++;
            else if (c == '\t') indent += 2;
            else break;
        }
        L.push_back({indent, t});
    }
    YNode root;
    if (L.empty()) return root;
    size_t i = 0;
    yaml_parse_into(root, L, i, L[0].indent, err);
    if (err.empty() && i < L.size()) err = "unparsed trailing content: '" + L[i].text + "'";
    return root;
}

// "2h45m" / "-1.5h" / "300ms" -> milliseconds.
bool parse_duration_ms(const std::string& s, long long& out) {
    std::string v = trim(s);
    if (v.empty()) {
        out = 0;
        return true;
    }
    long long sign = 1;
    size_t i = 0;
    if (v[0] == '-') {
        sign = -1;
        i = 1;
    } else if (v[0] == '+') {
        i = 1;
    }
    double total = 0;
    bool any = false;
    while (i < v.size()) {
        size_t start = i;
        while (i < v.size() && (std::isdigit((unsigned char)v[i]) || v[i] == '.')) i++;
        if (i == start) return false;
        double num = atof(v.substr(start, i - start).c_str());
        size_t us = i;
        while (i < v.size() && std::isalpha((unsigned char)v[i])) i++;
        std::string unit = v.substr(us, i - us);
        double mul;
        if (unit == "ns") mul = 1e-6;
        else if (unit == "us") mul = 1e-3;
        else if (unit == "ms") mul = 1.0;
        else if (unit == "s") mul = 1000.0;
        else if (unit == "m") mul = 60000.0;
        else if (unit == "h") mul = 3600000.0;
        else return false;
        total += num * mul;
        any = true;
    }
    if (!any) return false;
    out = sign * (long long)(total + 0.5);
    return true;
}

bool parse_int(const std::string& s, long long& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    long long v = strtoll(s.c_str(), &end, 0);
    if (!end || *end != '\0') return false;
    out = v;
    return true;
}

struct Emit {
    std::vector<std::string> events;
    std::vector<std::string> notes;
    std::string error;

    void note(const std::string& s) { notes.push_back(s); }
    void refuse(const std::string& s) {
        if (error.empty()) error = s;
    }
};

int io_method_bit(const std::string& m) {
    if (m == "write") return 1;
    if (m == "fsync") return 2;
    if (m == "open") return 4;
    if (m == "read") return 8;
    return 0;
}

std::string errno_seed_name(long long n) { return std::to_string(n); }

void compile_iochaos(const YNode& spec, long long at, Emit& e) {
    std::string action = spec.str("action", "fault");
    if (action != "fault") {
        e.refuse("IOChaos action '" + action + "' has no detsim-seed v1 event (only action: fault "
                 "maps today; latency/attrOverride/mistake are refused rather than approximated)");
        return;
    }
    long long errno_v = 0;
    if (!parse_int(spec.str("errno"), errno_v) || errno_v == 0) {
        e.refuse("IOChaos fault needs a numeric errno");
        return;
    }
    int ops = 15;
    if (const YNode* m = spec.get("methods")) {
        if (m->kind != YNode::LIST) {
            e.refuse("IOChaos methods must be a list");
            return;
        }
        ops = 0;
        std::string unsupported;
        for (const auto& it : m->list) {
            int bit = io_method_bit(it.scalar);
            if (bit)
                ops |= bit;
            else {
                if (!unsupported.empty()) unsupported += ",";
                unsupported += it.scalar;
            }
        }
        if (!unsupported.empty())
            e.note("dropped: IOChaos method(s) " + unsupported +
                   " have no ops bit in detsim-seed v1 (write/fsync/open/read only)");
        if (ops == 0) {
            e.refuse("IOChaos methods [" + unsupported + "] cannot be expressed in detsim-seed v1");
            return;
        }
    }
    long long percent = 100;
    if (spec.has("percent") && (!parse_int(spec.str("percent"), percent) || percent < 0 || percent > 100)) {
        e.refuse("IOChaos percent must be 0..100");
        return;
    }
    if (percent <= 0)
        e.refuse("IOChaos percent=0 injects nothing; omit the experiment instead");
    std::string path = spec.has("path") ? spec.str("path") : "";
    for (char c : path)
        if (c == ' ' || c == '\t') {
            e.refuse("IOChaos path='" + path + "' contains whitespace (not expressible in a seed)");
            return;
        }
    if (spec.has("duration"))
        e.note("dropped: duration=" + spec.str("duration") +
               " (a deterministic run is pinned by syscall sequence, not wall time; set the "
               "annotation wb.dev/until to close the window)");
    std::string ev = "disk.errno at=" + std::to_string(at) + " errno=" + errno_seed_name(errno_v) +
                     " ops=" + std::to_string(ops) + " count=0";
    if (!path.empty()) ev += " path=" + path;
    if (percent != 100) ev += " pct=" + std::to_string(percent);
    e.events.push_back(ev);
}

void compile_networkchaos(const YNode& spec, long long at, Emit& e) {
    std::string action = spec.str("action", "delay");
    std::string direction = spec.str("direction", "to");
    if (direction != "to")
        e.note("dropped: direction=" + direction +
               " (the seed injects at this workload's own syscall boundary, i.e. egress only)");
    if (spec.has("target") || spec.has("externalTargets"))
        e.note("dropped: target/externalTargets select a peer pod; in-process injection covers "
               "this workload's own calls");
    if (action == "loss") {
        const YNode* loss = spec.get("loss");
        long long pct = 0;
        if (!loss || !parse_int(loss->str("loss"), pct) || pct < 0 || pct > 100) {
            e.refuse("NetworkChaos loss needs a 0..100 percentage in spec.loss.loss");
            return;
        }
        if (loss->has("correlation") && loss->str("correlation") != "0")
            e.note("dropped: loss.correlation=" + loss->str("correlation") +
                   " (the deterministic draw is independent per call)");
        e.events.push_back("net.loss at=" + std::to_string(at) + " pct=" + std::to_string(pct));
    } else if (action == "delay") {
        const YNode* d = spec.get("delay");
        long long ms = 0;
        if (!d || !parse_duration_ms(d->str("latency"), ms)) {
            e.refuse("NetworkChaos delay needs spec.delay.latency (e.g. \"90ms\")");
            return;
        }
        if (d->has("jitter") && d->str("jitter") != "0ms" && d->str("jitter") != "0")
            e.note("dropped: delay.jitter=" + d->str("jitter") + " (a deterministic run has no jitter)");
        if (d->has("reorder") && !d->str("reorder").empty())
            e.note("dropped: delay.reorder is not modelled by detsim-seed v1");
        e.events.push_back("net.delay at=" + std::to_string(at) + " ms=" + std::to_string(ms));
    } else {
        e.refuse("NetworkChaos action '" + action + "' is not modelled by detsim-seed v1");
    }
}

void compile_timechaos(const YNode& spec, long long at, Emit& e) {
    long long ms = 0;
    if (!parse_duration_ms(spec.str("timeOffset"), ms) || ms == 0) {
        e.refuse("TimeChaos needs spec.timeOffset (e.g. \"10s\")");
        return;
    }
    if (const YNode* ids = spec.get("clockIds")) {
        if (ids->kind == YNode::LIST) {
            std::string other;
            for (const auto& c : ids->list) {
                if (c.scalar != "CLOCK_REALTIME" && c.scalar != "CLOCK_MONOTONIC") {
                    if (!other.empty()) other += ",";
                    other += c.scalar;
                }
            }
            if (!other.empty())
                e.note("dropped: clockIds " + other +
                       " (the deterministic clock is one stepped REALTIME/MONOTONIC pair)");
        }
    }
    if (spec.has("duration"))
        e.note("dropped: duration=" + spec.str("duration") +
               " (clock.jump is one-shot; set annotation wb.dev/until to close the window)");
    e.events.push_back("clock.jump at=" + std::to_string(at) + " ms=" + std::to_string(ms));
}

void compile_podchaos(const YNode& spec, long long at, Emit& e) {
    std::string action = spec.str("action", "pod-kill");
    long long grace = 0;
    if (spec.has("gracePeriod")) parse_int(spec.str("gracePeriod"), grace);
    if (action == "pod-kill" || action == "container-kill") {
        std::string sig = grace == 0 ? "SIGKILL" : "SIGTERM";
        e.events.push_back("proc.kill at=" + std::to_string(at) + " actor=0 count=1 signal=" + sig);
        if (spec.has("duration"))
            e.note("dropped: duration=" + spec.str("duration") + " (a kill is one-shot)");
        return;
    }
    if (action == "pod-failure") {
        // proc.pause needs a closed window: the end comes from the annotation wb.dev/until
        e.events.push_back("proc.pause at=" + std::to_string(at) + " actor=0");
        if (spec.has("duration"))
            e.note("dropped: duration=" + spec.str("duration") +
                   " (the pause window end is the annotation wb.dev/until)");
        return;
    }
    e.refuse("PodChaos action '" + action + "' is not modelled");
}

}  // namespace

int seed_from_chaosmesh(std::vector<std::string> args) {
    std::string in, out;
    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "-o" && i + 1 < args.size()) out = args[++i];
        else if (starts_with(args[i], "--out=")) out = args[i].substr(6);
        else if (args[i] == "--help" || args[i] == "-h") {
            printf("usage: wb seed from-chaosmesh CR.yaml [-o seed]\n");
            return 0;
        } else if (in.empty())
            in = args[i];
    }
    if (in.empty()) {
        fprintf(stderr, "usage: wb seed from-chaosmesh CR.yaml [-o seed]\n");
        return 2;
    }
    std::string text;
    if (!read_file(in, text)) {
        fprintf(stderr, "world-balance: cannot read %s\n", in.c_str());
        return 2;
    }
    std::string perr;
    YNode root = yaml_parse(text, perr);
    if (!perr.empty()) {
        fprintf(stderr, "world-balance: %s: %s\n", in.c_str(), perr.c_str());
        return 2;
    }
    std::string kind = root.str("kind");
    std::string api = root.str("apiVersion");
    if (kind.empty()) {
        fprintf(stderr, "world-balance: %s: not a Kubernetes object (no kind)\n", in.c_str());
        return 2;
    }
    if (!api.empty() && api != "chaos-mesh.org/v1alpha1")
        fprintf(stderr, "world-balance: note: apiVersion is '%s', expected chaos-mesh.org/v1alpha1\n",
                api.c_str());
    const YNode* meta = root.get("metadata");
    std::string name = meta ? meta->str("name", "?") : "?";
    const YNode* ann = meta ? meta->get("annotations") : nullptr;
    long long at = 1;
    if (ann && ann->has("wb.dev/at")) {
        if (!parse_int(ann->str("wb.dev/at"), at) || at < 0) {
            fprintf(stderr, "world-balance: %s: annotation wb.dev/at must be a non-negative integer\n",
                    in.c_str());
            return 2;
        }
    }
    long long seed_n = 1;
    if (ann && ann->has("wb.dev/seed") && parse_int(ann->str("wb.dev/seed"), seed_n)) {
    } else {
        seed_n = 1;
    }
    long long until = 0;
    if (ann && ann->has("wb.dev/until") && !parse_int(ann->str("wb.dev/until"), until)) {
        fprintf(stderr, "world-balance: %s: annotation wb.dev/until must be an integer seq\n",
                in.c_str());
        return 2;
    }
    const YNode* spec = root.get("spec");
    if (!spec || spec->kind != YNode::MAP) {
        fprintf(stderr, "world-balance: %s: missing spec\n", in.c_str());
        return 2;
    }
    Emit e;
    if (kind == "IOChaos")
        compile_iochaos(*spec, at, e);
    else if (kind == "NetworkChaos")
        compile_networkchaos(*spec, at, e);
    else if (kind == "TimeChaos")
        compile_timechaos(*spec, at, e);
    else if (kind == "PodChaos")
        compile_podchaos(*spec, at, e);
    else {
        e.refuse("kind '" + kind + "' is not compiled (TimeChaos, IOChaos fault, NetworkChaos "
                 "loss/delay)");
    }
    if (spec->has("mode") && spec->str("mode") != "one")
        e.note("dropped: selector mode=" + spec->str("mode") +
               " (one deterministic run = one workload; fan-out is the operator's job)");
    if (kind == "PodChaos" && spec->str("action") == "pod-failure" && until <= 0)
        e.refuse("PodChaos pod-failure is a pause window: set the annotation wb.dev/until=<seq> "
                 "(the tracer needs the window end to resume)");
    if (!e.error.empty()) {
        for (const auto& n : e.notes) fprintf(stderr, "world-balance: note: %s\n", n.c_str());
        fprintf(stderr, "world-balance: %s/%s: refused: %s\n", kind.c_str(), name.c_str(),
                e.error.c_str());
        return 2;
    }
    std::string body = "# detsim-seed v1 seed=" + std::to_string(seed_n) + "\n";
    for (const auto& ev : e.events)
        body += ev + (until > 0 ? " until=" + std::to_string(until) : "") + "\n";
    Seed s = Seed::loads(body);
    if (!s.ok) {
        fprintf(stderr, "world-balance: internal: generated seed rejected: %s\n", s.error.c_str());
        return 2;
    }
    std::string head = "# compiled from chaos-mesh.org/v1alpha1 " + kind + "/" + name + "\n";
    for (const auto& n : e.notes) head += "# " + n + "\n";
    std::string text_out = head + s.dumps();
    if (!out.empty()) {
        if (!write_file(out, text_out)) {
            fprintf(stderr, "world-balance: cannot write %s\n", out.c_str());
            return 2;
        }
        printf("%s hash=%s events=%zu\n", out.c_str(), s.hash().c_str(), s.events.size());
    } else {
        printf("%s", text_out.c_str());
        printf("# hash=%s\n", s.hash().c_str());
    }
    for (const auto& n : e.notes) fprintf(stderr, "world-balance: note: %s\n", n.c_str());
    return 0;
}

}  // namespace wb

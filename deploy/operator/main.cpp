// wb-operator: reconciles wb.dev/v1alpha1 DeterministicRun objects (C++ port
// of the Go controller-runtime operator). Talks to the Kubernetes API server
// directly over HTTP/JSON; TLS endpoints shell out to curl for the transport.
#include "../../tools/wb_util.hpp"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <netdb.h>
#include <signal.h>
#include <string>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace wbu;

namespace {

const char* phasePending = "Pending";
const char* phaseRunning = "Running";
const char* phaseSucceeded = "Succeeded";
const char* phaseFailed = "Failed";
const char* phaseRefused = "Refused";
const char* labelRun = "wb.dev/deterministicrun";
const char* verdictLabel = "wb.dev/verdict";

volatile sig_atomic_t g_stop = 0;
void on_sig(int) { g_stop = 1; }

struct Config {
    std::string server;
    std::string token;
    std::string cacert;
    std::string client_cert;
    std::string client_key;
    bool insecure = false;
};

// base64-decode a "DATA:<base64>" value written by load_config into a temp file.
std::string decode_to_file(const std::string& value, const std::string& path) {
    if (!starts_with(value, "DATA:")) return value;
    static const char* tb = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b64 = value.substr(5), bin;
    int val = 0, bits = -8;
    for (char c : b64) {
        if (c == '\n' || c == '\r') continue;
        const char* p = (c == '=') ? nullptr : std::strchr(tb, c);
        if (!p) break;
        val = (val << 6) + (int)(p - tb);
        bits += 6;
        if (bits >= 0) {
            bin.push_back((char)((val >> bits) & 0xff));
            bits -= 8;
        }
    }
    write_file(path, bin);
    return path;
}

bool read_small(const std::string& path, std::string& out) { return read_file(path, out); }

std::string unquote(const std::string& v) {
    std::string s = trim(v);
    if (s.size() >= 2 && (s.front() == '"' || s.front() == '\''))
        return s.substr(1, s.size() - 2);
    return s;
}

Config load_config() {
    Config c;
    std::string kc = std::getenv("KUBECONFIG") ? std::getenv("KUBECONFIG") : "";
    if (kc.empty()) kc = home_dir() + "/.kube/config";
    std::string text;
    if (read_file(kc, text)) {
        auto value_of = [](const std::string& line) -> std::string {
            size_t colon = line.find(':');
            return colon == std::string::npos ? std::string() : trim(line.substr(colon + 1));
        };
        for (auto& line : split_lines(text)) {
            std::string t = trim(line);
            if (starts_with(t, "server:")) c.server = unquote(value_of(t));
            else if (starts_with(t, "token:")) c.token = unquote(value_of(t));
            else if (starts_with(t, "certificate-authority:")) c.cacert = unquote(value_of(t));
            else if (starts_with(t, "insecure-skip-tls-verify:")) c.insecure = unquote(value_of(t)) == "true";
            else if (starts_with(t, "certificate-authority-data:")) c.cacert = "DATA:" + unquote(value_of(t));
            else if (starts_with(t, "client-certificate-data:")) c.client_cert = "DATA:" + unquote(value_of(t));
            else if (starts_with(t, "client-key-data:")) c.client_key = "DATA:" + unquote(value_of(t));
            else if (starts_with(t, "client-certificate:")) c.client_cert = unquote(value_of(t));
            else if (starts_with(t, "client-key:")) c.client_key = unquote(value_of(t));
        }
    }
    if (c.server.empty()) {
        const char* h = std::getenv("KUBERNETES_SERVICE_HOST");
        const char* p = std::getenv("KUBERNETES_SERVICE_PORT");
        if (h && p) {
            c.server = std::string("https://") + h + ":" + p;
            std::string tok, ca;
            if (read_file("/var/run/secrets/kubernetes.io/serviceaccount/token", tok)) c.token = trim(tok);
            if (read_file("/var/run/secrets/kubernetes.io/serviceaccount/ca.crt", ca))
                write_file("/tmp/wb-operator-ca.crt", ca), c.cacert = "/tmp/wb-operator-ca.crt";
        }
    }
    return c;
}

struct Resp {
    int status = 0;
    std::string body;
    bool ok = false;
};

std::string url_encode(const std::string& s) {
    std::string out;
    char b[8];
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~' || c == '/')
            out.push_back((char)c);
        else if (c == ' ')
            out += "%20";
        else {
            std::snprintf(b, sizeof b, "%%%02X", c);
            out += b;
        }
    }
    return out;
}

Resp http_form(const Config& cfg, const std::string& method, const std::string& path,
               const std::string& body, const std::string& content_type) {
    Resp r;
    std::string url = cfg.server;
    while (!url.empty() && url.back() == '/') url.pop_back();
    url += path;
    if (starts_with(url, "https://")) {
        std::string ca = cfg.cacert;
        ca = decode_to_file(ca, "/tmp/wb-operator-ca.crt");
        std::vector<std::string> argv = {"curl", "-sS", "-X", method, "-o", "-", "-w", "\n%{http_code}",
                                         "-H", "Accept: application/json"};
        if (!content_type.empty()) {
            argv.push_back("-H");
            argv.push_back("Content-Type: " + content_type);
        }
        if (!cfg.token.empty()) {
            argv.push_back("-H");
            argv.push_back("Authorization: Bearer " + cfg.token);
        }
        if (cfg.insecure) argv.push_back("-k");
        else if (!ca.empty()) {
            argv.push_back("--cacert");
            argv.push_back(ca);
        }
        // client certificate auth (the usual kubeconfig shape from k3s / kind)
        if (!cfg.client_cert.empty() && !cfg.client_key.empty()) {
            std::string cert = decode_to_file(cfg.client_cert, "/tmp/wb-operator-client.crt");
            std::string key = decode_to_file(cfg.client_key, "/tmp/wb-operator-client.key");
            argv.push_back("--cert");
            argv.push_back(cert);
            argv.push_back("--key");
            argv.push_back(key);
        }
        if (!body.empty() && method != "GET") {
            argv.push_back("--data-binary");
            argv.push_back(body);
        }
        argv.push_back(url);
        std::string out;
        int rc = run_capture(argv, out);
        if (rc != 0) return r;
        auto nl = out.rfind('\n');
        if (nl == std::string::npos) return r;
        r.status = std::atoi(out.substr(nl + 1).c_str());
        r.body = out.substr(0, nl);
        r.ok = true;
        return r;
    }
    // plain http://
    std::string hostport = url.substr(7);
    auto slash = hostport.find('/');
    std::string host = hostport.substr(0, slash);
    std::string abspath = slash == std::string::npos ? "/" : hostport.substr(slash);
    std::string h = host, port = "80";
    auto colon = host.find(':');
    if (colon != std::string::npos) {
        h = host.substr(0, colon);
        port = host.substr(colon + 1);
    }
    struct addrinfo hints, *res = nullptr;
    std::memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    if (::getaddrinfo(h.c_str(), port.c_str(), &hints, &res) != 0) return r;
    int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        ::freeaddrinfo(res);
        return r;
    }
    if (::connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        ::close(fd);
        ::freeaddrinfo(res);
        return r;
    }
    ::freeaddrinfo(res);
    std::string req = method + " " + abspath + " HTTP/1.1\r\nHost: " + host +
                      "\r\nAccept: application/json\r\nConnection: close\r\n";
    if (!cfg.token.empty()) req += "Authorization: Bearer " + cfg.token + "\r\n";
    if (!content_type.empty()) req += "Content-Type: " + content_type + "\r\n";
    if (!body.empty()) req += "Content-Length: " + std::to_string(body.size()) + "\r\n";
    req += "\r\n";
    if (method != "GET" && !body.empty()) req += body;
    size_t off = 0;
    while (off < req.size()) {
        ssize_t w = ::write(fd, req.data() + off, req.size() - off);
        if (w <= 0) break;
        off += (size_t)w;
    }
    std::string raw;
    char buf[8192];
    ssize_t n;
    while ((n = ::read(fd, buf, sizeof buf)) > 0) raw.append(buf, (size_t)n);
    ::close(fd);
    auto hdr_end = raw.find("\r\n\r\n");
    if (hdr_end == std::string::npos) return r;
    r.status = std::atoi(raw.substr(9, 3).c_str());
    r.body = raw.substr(hdr_end + 4);
    // de-chunk if needed
    if (raw.find("Transfer-Encoding: chunked") != std::string::npos) {
        std::string decoded;
        size_t p = 0;
        while (p < r.body.size()) {
            auto nl = r.body.find("\r\n", p);
            if (nl == std::string::npos) break;
            size_t len = std::strtoul(r.body.substr(p, nl - p).c_str(), nullptr, 16);
            if (len == 0) break;
            decoded += r.body.substr(nl + 2, len);
            p = nl + 2 + len + 2;
        }
        r.body = decoded;
    }
    r.ok = true;
    return r;
}

Resp api(const Config& cfg, const std::string& method, const std::string& path,
         const std::string& body = "", const std::string& ct = "") {
    return http_form(cfg, method, path, body, ct);
}

std::string get_nested(const Json& j, const std::vector<std::string>& path, const std::string& def = "") {
    const Json* cur = &j;
    for (auto& k : path) {
        cur = cur->get(k);
        if (!cur) return def;
    }
    return cur->is_str() ? cur->str : def;
}

Json labels_for(const std::string& run_name) {
    Json l = Json::object();
    l.set(labelRun, Json::string(run_name));
    return l;
}

std::string owner_ref(const Json& run) {
    Json ref = Json::object();
    ref.set("apiVersion", Json::string("wb.dev/v1alpha1"));
    ref.set("kind", Json::string("DeterministicRun"));
    ref.set("name", Json::string(get_nested(run, {"metadata", "name"})));
    ref.set("uid", Json::string(get_nested(run, {"metadata", "uid"})));
    ref.set("controller", Json::boolean(true));
    ref.set("blockOwnerDeletion", Json::boolean(true));
    Json arr = Json::array();
    arr.push(ref);
    return arr.dump();
}

Json build_status(const Json& st) { return st; }

void patch_status(const Config& cfg, const Json& run, Json status_obj) {
    std::string ns = get_nested(run, {"metadata", "namespace"});
    std::string name = get_nested(run, {"metadata", "name"});
    std::string resourceVersion = get_nested(run, {"metadata", "resourceVersion"});
    std::string gen = std::to_string(run.at("metadata").at("generation").i64_or(0));
    status_obj.set("observedGeneration", Json::integer(std::atoll(gen.c_str())));
    Json body = Json::object();
    body.set("status", status_obj);
    body.set("metadata", Json::object());
    api(cfg, "PATCH", "/apis/wb.dev/v1alpha1/namespaces/" + ns + "/deterministicruns/" + name + "/status",
        body.dump(), "application/merge-patch+json");
    (void)resourceVersion;
}

struct Verdict {
    bool matched = false;
    std::string kind, plan, trace;
};

Verdict parse_verdict(const std::string& text) {
    Verdict v;
    // ^RESULT: (\S+) plan=(\S+) trace-hash=(\S+)
    std::string t = trim(text);
    if (!starts_with(t, "RESULT: ")) return v;
    auto toks = split_ws(t);
    if (toks.size() < 4) return v;
    v.kind = toks[1];
    for (auto& tok : toks) {
        if (starts_with(tok, "plan=")) v.plan = tok.substr(5);
        if (starts_with(tok, "trace-hash=")) v.trace = tok.substr(11);
    }
    if (v.plan.empty() || v.trace.empty()) return v;
    v.matched = true;
    return v;
}

void reconcile(const Config& cfg, const Json& run) {
    std::string name = get_nested(run, {"metadata", "name"});
    std::string ns = get_nested(run, {"metadata", "namespace"});
    const Json& spec = run.at("spec");
    std::string chaos = spec.at("chaos").str_or("");
    std::string image = get_nested(spec, {"workload", "image"});
    if (chaos.empty() || image.empty()) {
        Json st = Json::object();
        st.set("phase", Json::string(phaseFailed));
        st.set("message", Json::string("spec.chaos and spec.workload.image are required"));
        patch_status(cfg, run, st);
        return;
    }
    std::string jobName = name + "-wb";
    std::string cmName = jobName + "-chaos";
    // 1. ConfigMap
    Resp cm = api(cfg, "GET", "/api/v1/namespaces/" + ns + "/configmaps/" + cmName);
    if (cm.status == 404) {
        Json obj = Json::object();
        Json meta = Json::object();
        meta.set("name", Json::string(cmName));
        meta.set("namespace", Json::string(ns));
        meta.set("labels", labels_for(name));
        Json owners;
        json_parse(owner_ref(run), owners);
        meta.set("ownerReferences", owners);
        obj.set("apiVersion", Json::string("v1"));
        obj.set("kind", Json::string("ConfigMap"));
        obj.set("metadata", meta);
        Json data = Json::object();
        data.set("chaos.yaml", Json::string(chaos));
        obj.set("data", data);
        api(cfg, "POST", "/api/v1/namespaces/" + ns + "/configmaps", obj.dump(), "application/json");
        return;
    }
    // 2. Job
    Resp jobResp = api(cfg, "GET", "/apis/batch/v1/namespaces/" + ns + "/jobs/" + jobName);
    Json job;
    if (jobResp.status == 404) {
        long long repeat = spec.at("repeat").i64_or(0);
        if (repeat <= 0) repeat = 2;
        bool sysptrace = true;
        if (const Json* p = spec.get("addSysPtrace")) {
            if (p->is_bool()) sysptrace = p->b;
        }
        long long expectExit = spec.at("expectExit").i64_or(0);
        Json obj = Json::object();
        obj.set("apiVersion", Json::string("batch/v1"));
        obj.set("kind", Json::string("Job"));
        Json meta = Json::object();
        meta.set("name", Json::string(jobName));
        meta.set("namespace", Json::string(ns));
        meta.set("labels", labels_for(name));
        Json owners;
        json_parse(owner_ref(run), owners);
        meta.set("ownerReferences", owners);
        obj.set("metadata", meta);
        Json jspec = Json::object();
        jspec.set("backoffLimit", Json::integer(0));
        if (spec.at("ttlSecondsAfterFinished").i64_or(0) > 0)
            jspec.set("ttlSecondsAfterFinished", Json::integer(spec.at("ttlSecondsAfterFinished").i64_or(0)));
        Json tmpl = Json::object();
        Json tmeta = Json::object();
        tmeta.set("labels", labels_for(name));
        tmpl.set("metadata", tmeta);
        Json podspec = Json::object();
        podspec.set("restartPolicy", Json::string("Never"));
        if (const Json* ns_sel = spec.get("nodeSelector"))
            if (ns_sel->is_obj()) podspec.set("nodeSelector", *ns_sel);
        Json container = Json::object();
        container.set("name", Json::string("wb"));
        container.set("image", Json::string(image));
        if (!get_nested(spec, {"imagePullPolicy"}).empty())
            container.set("imagePullPolicy", Json::string(get_nested(spec, {"imagePullPolicy"})));
        if (const Json* cmd = spec.at("workload").get("command"))
            if (cmd->is_arr()) container.set("args", *cmd);
        Json env = Json::array();
        auto add_env = [&](const std::string& k, const std::string& v) {
            Json e = Json::object();
            e.set("name", Json::string(k));
            e.set("value", Json::string(v));
            env.push(e);
        };
        add_env("CHAOS_FILE", "/chaos/chaos.yaml");
        add_env("WB_REPEAT", std::to_string(repeat));
        add_env("WB_EXPECT_EXIT", std::to_string(expectExit));
        container.set("env", env);
        Json sc = Json::object();
        if (sysptrace) {
            Json caps = Json::object();
            Json add = Json::array();
            add.push(Json::string("SYS_PTRACE"));
            caps.set("add", add);
            sc.set("capabilities", caps);
        }
        container.set("securityContext", sc);
        Json mounts = Json::array();
        {
            Json m1 = Json::object();
            m1.set("name", Json::string("chaos"));
            m1.set("mountPath", Json::string("/chaos"));
            m1.set("readOnly", Json::boolean(true));
            mounts.push(m1);
            Json m2 = Json::object();
            m2.set("name", Json::string("work"));
            m2.set("mountPath", Json::string("/work"));
            mounts.push(m2);
        }
        container.set("volumeMounts", mounts);
        Json containers = Json::array();
        containers.push(container);
        podspec.set("containers", containers);
        Json vols = Json::array();
        {
            Json v1 = Json::object();
            v1.set("name", Json::string("chaos"));
            Json cmv = Json::object();
            cmv.set("name", Json::string(cmName));
            v1.set("configMap", cmv);
            vols.push(v1);
            Json v2 = Json::object();
            v2.set("name", Json::string("work"));
            v2.set("emptyDir", Json::object());
            vols.push(v2);
        }
        podspec.set("volumes", vols);
        tmpl.set("spec", podspec);
        jspec.set("template", tmpl);
        obj.set("spec", jspec);
        api(cfg, "POST", "/apis/batch/v1/namespaces/" + ns + "/jobs", obj.dump(), "application/json");
        Json st = Json::object();
        st.set("phase", Json::string(phaseRunning));
        st.set("jobName", Json::string(jobName));
        st.set("message", Json::string("job created"));
        patch_status(cfg, run, st);
        return;
    }
    if (!json_parse(jobResp.body, job)) return;
    long long succeeded = get_nested(job, {"status", "succeeded"}).empty() ? 0 : 0;
    if (const Json* s = job.get("status")) succeeded = s->at("succeeded").i64_or(0);
    long long failed = 0;
    if (const Json* s = job.get("status")) failed = s->at("failed").i64_or(0);
    if (succeeded > 0 || failed > 0) {
        // read the termination message from matching pods
        std::string verdict, message;
        Resp pods = api(cfg, "GET", "/api/v1/namespaces/" + ns + "/pods?labelSelector=" +
                                         url_encode(std::string(labelRun) + "=" + name));
        Json pj;
        if (pods.status == 200 && json_parse(pods.body, pj)) {
            for (const auto& p : pj.at("items").arr) {
                for (const auto& cs : p.at("status").at("containerStatuses").arr) {
                    const Json* st = cs.get("state");
                    if (!st) continue;
                    const Json* term = st->get("terminated");
                    if (term && term->is_obj()) {
                        std::string m = term->at("message").str_or("");
                        if (!m.empty()) {
                            verdict = trim(m);
                            message = m;
                            break;
                        }
                    }
                    const Json* wait = st->get("waiting");
                    if (wait && wait->is_obj()) {
                        std::string reason = wait->at("reason").str_or("");
                        if (!reason.empty())
                            message = "pod waiting: " + reason + " " + wait->at("message").str_or("");
                    }
                }
            }
        }
        Json st = Json::object();
        st.set("jobName", Json::string(jobName));
        st.set("message", Json::string(message));
        Verdict v = parse_verdict(verdict);
        if (v.matched) {
            st.set("planHash", Json::string(v.plan));
            st.set("traceHash", Json::string(v.trace));
            st.set("message", Json::string(verdict));
            st.set("match", Json::boolean(v.kind == "MATCH"));
            if (v.kind == "MATCH")
                st.set("phase", Json::string(succeeded > 0 ? phaseSucceeded : phaseFailed));
            else if (v.kind == "REFUSED")
                st.set("phase", Json::string(phaseRefused));
            else
                st.set("phase", Json::string(phaseFailed));
        } else if (succeeded > 0) {
            st.set("phase", Json::string(phaseSucceeded));
            st.set("message", Json::string(verdict));
        } else {
            st.set("phase", Json::string(phaseFailed));
            st.set("message", Json::string(message.empty() ? "job failed without a verdict" : message));
        }
        patch_status(cfg, run, st);
        return;
    }
    Json st = Json::object();
    st.set("phase", Json::string(phaseRunning));
    st.set("jobName", Json::string(jobName));
    st.set("message", Json::string("waiting for the job"));
    patch_status(cfg, run, st);
}

}  // namespace

int main(int argc, char** argv) {
    std::string metrics = "0";
    bool once = false;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if ((a == "--metrics-bind-address" || a == "-metrics-bind-address") && i + 1 < argc)
            metrics = argv[++i];
        else if (a == "--once") once = true;
    }
    (void)metrics;
    ::signal(SIGINT, on_sig);
    ::signal(SIGTERM, on_sig);
    Config cfg = load_config();
    if (cfg.server.empty()) {
        std::fprintf(stderr, "wb-operator: no Kubernetes API server configured (KUBECONFIG)\n");
        return 2;
    }
    std::printf("wb-operator running (server=%s)\n", cfg.server.c_str());
    std::fflush(stdout);
    while (!g_stop) {
        Resp list = api(cfg, "GET", "/apis/wb.dev/v1alpha1/deterministicruns");
        if (list.status == 200) {
            Json j;
            if (json_parse(list.body, j)) {
                for (const auto& run : j.at("items").arr) {
                    if (g_stop) break;
                    reconcile(cfg, run);
                }
            }
        }
        if (once) break;
        for (int i = 0; i < 20 && !g_stop; i++) usleep(100000);
    }
    return 0;
}

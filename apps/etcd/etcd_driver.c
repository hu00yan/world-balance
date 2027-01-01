// etcd_driver.c -- deterministic etcd v3 workload: put/get + streaming watch over the
// gRPC-gateway HTTP API, then SIGTERM.
// usage: etcd_driver <etcd-binary> [port] [peer-port]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <time.h>

static int connect_port(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) return fd;
    close(fd);
    return -1;
}

static int connect_retry(int port) {
    for (int i = 0; i < 500; i++) {
        int fd = connect_port(port);
        if (fd >= 0) return fd;
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }
    return -1;
}

static int send_all(int fd, const char *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, buf + off, n - off);
        if (w <= 0) return -1;
        off += (size_t)w;
    }
    return 0;
}

// POST body to 127.0.0.1:port/path on a fresh Connection: close connection.
// returns HTTP status, copies body (after the blank line) into resp.
static int http_post(int port, const char *path, const char *body, char *resp, int cap) {
    int fd = connect_port(port);
    if (fd < 0) return -1;
    char req[4096];
    int rn = snprintf(req, sizeof req,
        "POST %s HTTP/1.1\r\n"
        "Host: 127.0.0.1:%d\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n\r\n%s",
        path, port, strlen(body), body);
    if (send_all(fd, req, (size_t)rn) != 0) { close(fd); return -1; }
    char buf[16384];
    int n = 0;
    for (;;) {
        if (n >= (int)sizeof buf - 1) break;
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - (size_t)n);
        if (r <= 0) break;
        n += (int)r;
    }
    close(fd);
    buf[n] = 0;
    int status = -1;
    if (n > 5 && strncmp(buf, "HTTP/1.", 7) == 0) status = atoi(strchr(buf, ' ') + 1);
    char *sep = strstr(buf, "\r\n\r\n");
    if (resp && cap > 0) {
        const char *b = sep ? sep + 4 : "";
        snprintf(resp, (size_t)cap, "%s", b);
    }
    return status;
}

int main(int argc, char **argv) {
    setpgid(0, 0);
    if (argc < 2) { fprintf(stderr, "usage: etcd_driver <etcd> [port] [peer-port]\n"); return 2; }
    const char *etcd_bin = argv[1];
    int port = argc > 2 ? atoi(argv[2]) : 23790;
    int pport = argc > 3 ? atoi(argv[3]) : 23800;

    mkdir("data", 0755);
    mkdir("logs", 0755);

    char curl[128], cpeer[128], ccluster[256], cdata[64];
    snprintf(curl, sizeof curl, "http://127.0.0.1:%d", port);
    snprintf(cpeer, sizeof cpeer, "http://127.0.0.1:%d", pport);
    snprintf(ccluster, sizeof ccluster, "n1=%s", cpeer);
    snprintf(cdata, sizeof cdata, "./data");

    pid_t pid = fork();
    if (pid == 0) {
        execl(etcd_bin, "etcd",
              "--name", "n1",
              "--data-dir", cdata,
              "--listen-client-urls", curl,
              "--advertise-client-urls", curl,
              "--listen-peer-urls", cpeer,
              "--initial-advertise-peer-urls", cpeer,
              "--initial-cluster", ccluster,
              "--log-level", "error",
              (char *)NULL);
        _exit(127);
    }

    // Wait until the gateway serves HTTP.
    char resp[8192];
    int status = -1;
    for (int i = 0; i < 2000; i++) {
        status = http_post(port, "/v3/kv/range", "{\"key\":\"cmVhZHk=\"}", resp, sizeof resp);
        if (status == 200) break;
        struct timespec ts = {0, 10000000};
        nanosleep(&ts, NULL);
    }
    printf("READY status=%d\n", status);
    if (status != 200) { return 3; }

    static const char *puts[4][3] = {
        {"/v3/kv/put", "{\"key\":\"YWxwaGE=\",\"value\":\"b25l\"}", "alpha=one"},
        {"/v3/kv/put", "{\"key\":\"YmV0YQ==\",\"value\":\"dHdv\"}", "beta=two"},
        {"/v3/kv/put", "{\"key\":\"Z2FtbWE=\",\"value\":\"dGhyZWU=\"}", "gamma=three"},
        {"/v3/kv/range", "{\"key\":\"YWxwaGE=\"}", "get alpha"},
    };
    for (int i = 0; i < 4; i++) {
        status = http_post(port, puts[i][0], puts[i][1], resp, sizeof resp);
        int found = i == 3 ? strstr(resp, "\"value\":\"b25l\"") != NULL
                           : strstr(resp, "\"revision\"") != NULL;
        printf("OP %d %s status=%d ok=%d\n", i, puts[i][2], status, found);
    }

    // Watch alpha on a long-lived connection, then update it and read the event.
    int wfd = connect_port(port);
    const char *wbody = "{\"create_request\":{\"key\":\"YWxwaGE=\"}}";
    char wreq[512];
    int wrn = snprintf(wreq, sizeof wreq,
        "POST /v3/watch HTTP/1.1\r\n"
        "Host: 127.0.0.1:%d\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n\r\n%s",
        port, strlen(wbody), wbody);
    send_all(wfd, wreq, (size_t)wrn);

    status = http_post(port, "/v3/kv/put", "{\"key\":\"YWxwaGE=\",\"value\":\"dXBkYXRlZA==\"}", resp,
                       sizeof resp);
    printf("WATCH put status=%d\n", status);

    char wbuf[8192];
    int wn = 0, got = 0;
    for (int i = 0; i < 16 && !got; i++) {
        ssize_t r = read(wfd, wbuf + wn, sizeof wbuf - 1 - (size_t)wn);
        if (r <= 0) break;
        wn += (int)r;
        wbuf[wn] = 0;
        if (strstr(wbuf, "dXBkYXRlZA==")) got = 1;
    }
    printf("WATCH event=%d bytes=%d\n", got, wn);
    close(wfd);

    status = http_post(port, "/v3/kv/range", "{\"key\":\"YWxwaGE=\"}", resp, sizeof resp);
    printf("GET-after-watch status=%d value_updated=%d\n", status,
           strstr(resp, "\"value\":\"dXBkYXRlZA==\"") != NULL);

    printf("workload done\n");
    (void)pid;
    return 0;
}

// coredns_driver.c -- deterministic CoreDNS workload: serve a Corefile with the file
// plugin and answer A/AAAA queries for example.test over UDP, then SIGTERM.
// usage: coredns_driver <coredns-binary> [port]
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

static void put(const char *p, const char *s) {
    FILE *f = fopen(p, "wb");
    if (!f) { perror(p); exit(2); }
    fputs(s, f);
    fclose(f);
}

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
    for (int i = 0; i < 2000; i++) {
        int fd = connect_port(port);
        if (fd >= 0) { close(fd); return 0; }
        struct timespec ts = {0, 10000000};
        nanosleep(&ts, NULL);
    }
    return -1;
}

static int encode_name(const char *name, unsigned char *out) {
    int n = 0;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        int len = dot ? (int)(dot - p) : (int)strlen(p);
        if (len == 0 || len > 63) break;
        out[n++] = (unsigned char)len;
        memcpy(out + n, p, (size_t)len);
        n += len;
        if (!dot) break;
        p = dot + 1;
    }
    out[n++] = 0;
    return n;
}

static int qtype(const char *s) { return strcmp(s, "AAAA") == 0 ? 28 : 1; }

// returns rcode, fills answers count and first A ip ("" if none)
static int dns_query(int port, const char *name, const char *qtype_s, int *ancount, char *ip) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);

    unsigned char q[512];
    memset(q, 0, sizeof q);
    q[0] = 0x12; q[1] = 0x34;           // id
    q[2] = 0x01; q[3] = 0x00;           // RD
    q[4] = 0x00; q[5] = 0x01;           // QDCOUNT=1
    int qn = 12 + encode_name(name, q + 12);
    int qt = qtype(qtype_s);
    q[qn++] = (unsigned char)(qt >> 8); q[qn++] = (unsigned char)(qt & 0xff);
    q[qn++] = 0x00; q[qn++] = 0x01;     // IN

    sendto(fd, q, (size_t)qn, 0, (struct sockaddr *)&a, sizeof a);
    unsigned char r[1024];
    ssize_t rn = recvfrom(fd, r, sizeof r, 0, NULL, NULL);
    close(fd);
    ip[0] = 0;
    *ancount = -1;
    if (rn < 12) return -1;
    int rcode = r[3] & 0x0f;
    *ancount = (r[6] << 8) | r[7];
    // walk question
    int off = 12;
    while (off < rn && r[off] != 0) {
        if ((r[off] & 0xc0) == 0xc0) { off += 2; break; }
        off += 1 + r[off];
    }
    if (r[off] == 0) off += 1;
    off += 4;
    for (int i = 0; i < *ancount && off + 10 <= rn; i++) {
        if ((r[off] & 0xc0) == 0xc0) off += 2;
        else { while (off < rn && r[off] != 0) off += 1 + r[off]; off += 1; }
        if (off + 10 > rn) break;
        int type = (r[off] << 8) | r[off + 1];
        int rdlen = (r[off + 8] << 8) | r[off + 9];
        off += 10;
        if (type == 1 && rdlen == 4 && off + 4 <= rn) {
            snprintf(ip, 32, "%u.%u.%u.%u", r[off], r[off + 1], r[off + 2], r[off + 3]);
            break;
        }
        off += rdlen;
    }
    return rcode;
}

int main(int argc, char **argv) {
    setpgid(0, 0);
    if (argc < 2) { fprintf(stderr, "usage: coredns_driver <coredns> [port]\n"); return 2; }
    const char *bin = argv[1];
    int port = argc > 2 ? atoi(argv[2]) : 10530;

    char core[512];
    snprintf(core, sizeof core,
        ".:%d {\n"
        "    file db.example.test example.test\n"
        "    errors\n"
        "}\n", port);
    put("Corefile", core);
    put("db.example.test",
        "$ORIGIN example.test.\n"
        "$TTL 3600\n"
        "@ IN SOA ns.example.test. hostmaster.example.test. 1 7200 1800 1209600 3600\n"
        "@ IN NS ns.example.test.\n"
        "ns IN A 10.0.0.53\n"
        "web IN A 10.10.0.1\n"
        "api IN A 10.10.0.2\n");

    pid_t pid = fork();
    if (pid == 0) {
        execl(bin, "coredns", "-conf", "Corefile", (char *)NULL);
        _exit(127);
    }
    if (connect_retry(port) != 0) { printf("READY_FAIL\n"); return 3; }
    printf("READY\n");

    static const char *qs[6][2] = {
        {"web.example.test", "A"},
        {"api.example.test", "A"},
        {"ghost.example.test", "A"},
        {"web.example.test", "AAAA"},
        {"ns.example.test", "A"},
        {"web.example.test", "A"},
    };
    for (int i = 0; i < 6; i++) {
        int an = -1;
        char ip[32];
        int rcode = dns_query(port, qs[i][0], qs[i][1], &an, ip);
        printf("Q %d %s %s rcode=%d an=%d ip=%s\n", i, qs[i][0], qs[i][1], rcode, an, ip);
    }

    printf("workload done\n");
    (void)pid;
    return 0;
}

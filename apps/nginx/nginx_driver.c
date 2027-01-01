// nginx_driver.c -- deterministic HTTP workload against a single-process nginx.
// usage: nginx_driver [port]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <fcntl.h>

static void put(const char *p, const char *s) {
    FILE *f = fopen(p, "wb");
    if (!f) { perror(p); exit(2); }
    fputs(s, f);
    fclose(f);
}

static void write_conf(int port) {
    char c[4096];
    snprintf(c, sizeof c,
        "user root;\n"
        "worker_processes 1;\n"
        "master_process off;\n"
        "daemon off;\n"
        "pid nginx.pid;\n"
        "error_log logs/error.log crit;\n"
        "events { worker_connections 16; }\n"
        "http {\n"
        "  access_log logs/access.log combined;\n"
        "  client_body_temp_path tmp_body;\n"
        "  proxy_temp_path tmp_proxy;\n"
        "  fastcgi_temp_path tmp_fcgi;\n"
        "  uwsgi_temp_path tmp_uwsgi;\n"
        "  scgi_temp_path tmp_scgi;\n"
        "  server {\n"
        "    listen 127.0.0.1:%d;\n"
        "    root html;\n"
        "    location / { index index.html; }\n"
        "  }\n"
        "}\n", port);
    put("nginx.conf", c);
}

static int connect_retry(int port) {
    for (int i = 0; i < 200; i++) {
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((unsigned short)port);
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) return fd;
        close(fd);
        struct timespec ts = {0, 1000000};
        nanosleep(&ts, NULL);
    }
    return -1;
}

static void request(int port, const char *path, const char *out) {
    int fd = connect_retry(port);
    if (fd < 0) { printf("CONNECT_FAIL %s\n", path); return; }
    char req[512];
    int n = snprintf(req, sizeof req,
        "GET %s HTTP/1.0\r\nHost: localhost\r\nConnection: close\r\n\r\n", path);
    ssize_t w = write(fd, req, (size_t)n);
    (void)w;
    static char resp[16384];
    size_t total = 0;
    ssize_t r;
    while ((r = read(fd, resp + total, sizeof resp - total)) > 0 &&
           total + (size_t)r < sizeof resp) {
        total += (size_t)r;
    }
    close(fd);
    FILE *f = fopen(out, "wb");
    if (f) { fwrite(resp, 1, total, f); fclose(f); }
    printf("GET %s bytes=%zu\n", path, total);
}

int main(int argc, char **argv) {
    setpgid(0, 0);
    int port = argc > 1 ? atoi(argv[1]) : 18080;
    mkdir("logs", 0755);
    mkdir("html", 0755);
    mkdir("tmp_body", 0755);
    mkdir("tmp_proxy", 0755);
    mkdir("tmp_fcgi", 0755);
    mkdir("tmp_uwsgi", 0755);
    mkdir("tmp_scgi", 0755);
    put("html/index.html",
        "<html><head><title>wb-apps nginx</title></head>\n"
        "<body><h1>world-balance nginx workload</h1>\n"
        "seed-visible text: 0123456789abcdef</body></html>\n");
    put("html/static.txt", "static asset line 1\nstatic asset line 2\n");
    struct timespec ft[2] = {{1700000000, 0}, {1700000000, 0}};
    utimensat(AT_FDCWD, "html/index.html", ft, 0);
    utimensat(AT_FDCWD, "html/static.txt", ft, 0);
    utimensat(AT_FDCWD, "html", ft, 0);
    write_conf(port);

    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGTERM);
    sigprocmask(SIG_BLOCK, &set, NULL);
    pid_t pid = fork();
    if (pid == 0) {
        sigprocmask(SIG_UNBLOCK, &set, NULL);
        execl("/usr/sbin/nginx", "nginx", "-p", ".", "-c", "nginx.conf", (char *)NULL);
        _exit(127);
    }
    request(port, "/", "out_index.html");
    request(port, "/static.txt", "out_static.txt");
    request(port, "/missing", "out_404.txt");
    request(port, "/", "out_index2.html");

    kill(0, SIGTERM);
    return 0;
}

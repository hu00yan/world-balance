// redis_driver.c -- deterministic Redis workload: SET/INCR/LPUSH, RDB SAVE, AOF, then SHUTDOWN.
// usage: redis_driver [port]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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

static void write_conf(int port) {
    char c[2048];
    snprintf(c, sizeof c,
        "port %d\n"
        "bind 127.0.0.1\n"
        "daemonize no\n"
        "dir ./data\n"
        "dbfilename dump.rdb\n"
        "appendonly yes\n"
        "appendfilename appendonly.aof\n"
        "appendfsync always\n"
        "save \"\"\n"
        "logfile \"\"\n"
        "loglevel warning\n"
        "pidfile logs/redis.pid\n", port);
    put("redis.conf", c);
}

static int connect_retry(int port) {
    for (int i = 0; i < 300; i++) {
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

static int send_cmd(int fd, const char *cmd) {
    return (int)write(fd, cmd, strlen(cmd));
}

static int read_line(int fd, char *buf, int cap) {
    int n = 0;
    for (int i = 0; i < 64; i++) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r <= 0) break;
        if (n < cap - 1) buf[n++] = c;
        if (c == '\n') break;
    }
    buf[n] = 0;
    return n;
}

int main(int argc, char **argv) {
    setpgid(0, 0);
    int port = argc > 1 ? atoi(argv[1]) : 16379;
    mkdir("data", 0755);
    mkdir("logs", 0755);
    write_conf(port);

    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/bin/redis-server", "redis-server", "redis.conf", (char *)NULL);
        _exit(127);
    }
    int fd = connect_retry(port);
    if (fd < 0) { printf("CONNECT_FAIL\n"); return 3; }

    static const char *cmds[] = {
        "SET alpha one\r\n",
        "SET beta two\r\n",
        "SET gamma three\r\n",
        "INCR counter\r\n",
        "INCR counter\r\n",
        "LPUSH mylist a b c\r\n",
        "SAVE\r\n",
        "SET delta after-rdb\r\n",
        "GET alpha\r\n",
        NULL
    };
    int replies = 0;
    char line[256];
    for (int i = 0; cmds[i]; i++) {
        send_cmd(fd, cmds[i]);
        int n = read_line(fd, line, sizeof line);
        if (n > 0) replies++;
        printf("CMD %d reply=%s", i, line);
        printf("\n");
    }
    send_cmd(fd, "SHUTDOWN NOSAVE\r\n");
    /* server closes the connection and exits */
    char c;
    while (read(fd, &c, 1) > 0) {}
    close(fd);
    int st = 0;
    waitpid(pid, &st, 0);
    printf("redis_replies=%d exit=%d\n", replies, WIFEXITED(st) ? WEXITSTATUS(st) : -1);
    return 0;
}

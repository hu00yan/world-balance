/* target.c — fixed deterministic workload for the detsim harness sanity tests.
 *   target transact <file> <ops>   does file write/read, clock, getrandom, socketpair net ops per op
 *   target bench    <file> <ops>   same loop, prints timing (used by speedbench)
 * Exits 3 on disk error, 4 on socket error.
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

static long raw_syscall(long n, long a, long b, long c) {
    return syscall(n, a, b, c);
}

static unsigned long long mix(unsigned long long h, unsigned long long x) {
    h ^= x;
    h *= 0x100000001b3ULL;
    return h;
}

int main(int argc, char **argv) {
    if (argc < 4) { fprintf(stderr, "usage: target transact|bench <file> <ops>\n"); return 2; }
    int bench = !strcmp(argv[1], "bench");
    const char *path = argv[2];
    int ops = atoi(argv[3]);

    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { printf("disk_err:open\n"); return 3; }

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) != 0) { printf("net_err:socketpair\n"); return 4; }

    unsigned long long h = 0xcbf29ce484222325ULL;
    char payload[64];
    char rbuf[128];

    for (int i = 0; i < ops; i++) {
        int n = snprintf(payload, sizeof payload, "op-%d\n", i);
        if (pwrite(fd, payload, (size_t)n, (off_t)i * 32) != n) { printf("disk_err:write\n"); return 3; }
        if (pread(fd, rbuf, (size_t)n, (off_t)i * 32) != n) { printf("disk_err:read\n"); return 3; }
        h = mix(h, (unsigned long long)n);

        struct timespec ts;
        if (clock_gettime(CLOCK_REALTIME, &ts) != 0) { printf("clock_err\n"); return 5; }
        h = mix(h, (unsigned long long)ts.tv_sec * 1000000000ULL + (unsigned long long)ts.tv_nsec);

        unsigned char r[8];
        if (raw_syscall(318 /*getrandom*/, (long)r, 8, 0) != 8) { printf("rand_err\n"); return 5; }
        for (int k = 0; k < 8; k++) h = mix(h, r[k]);

        if (sendto(sv[0], payload, (size_t)n, 0, NULL, 0) != n) { printf("net_err:send\n"); return 4; }
        ssize_t got = recvfrom(sv[1], rbuf, sizeof rbuf, 0, NULL, NULL);
        if (got != n) { printf("net_err:recv\n"); return 4; }
        h = mix(h, (unsigned long long)got);
    }

    close(sv[0]); close(sv[1]); close(fd);
    printf("RESULT checksum=%016llx ops=%d\n", h, ops);
    if (bench) {
        struct timespec t2;
        clock_gettime(CLOCK_MONOTONIC, &t2);
        printf("DONE sec=%ld nsec=%ld\n", (long)t2.tv_sec, (long)t2.tv_nsec);
    }
    return 0;
}

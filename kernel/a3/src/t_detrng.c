#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/wait.h>

static uint64_t rdtsc(void) {
    unsigned lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static long getrand(unsigned char *b, size_t n) {
    return syscall(SYS_getrandom, b, n, 0);
}

static void dump(const char *tag) {
    unsigned char b[16];
    long r = getrand(b, sizeof b);
    printf("%s r=%ld ", tag, r);
    for (unsigned i = 0; i < sizeof b; i++)
        printf("%02x", b[i]);
    printf("\n");
    fflush(stdout);
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "global";

    if (!strcmp(mode, "global")) {
        dump("parent-1");
        dump("parent-2");
        pid_t pid = fork();
        if (pid == 0) {
            dump("child-1");
            dump("child-2");
            _exit(0);
        }
        waitpid(pid, NULL, 0);
        dump("parent-post");
    } else if (!strcmp(mode, "optin")) {
        dump("unscoped-1");
        int fd = open("/proc/self/detsim_rng", O_WRONLY);
        if (fd < 0) { perror("open detsim_rng"); return 1; }
        if (write(fd, "1", 1) != 1) { perror("write detsim_rng"); return 1; }
        close(fd);
        fd = open("/proc/self/detsim_rng", O_RDONLY);
        char sb[8] = {0};
        if (fd >= 0) { read(fd, sb, sizeof(sb) - 1); close(fd); }
        printf("proc-state=%s", sb);
        dump("scoped-1");
        dump("scoped-2");
        pid_t pid = fork();
        if (pid == 0) {
            dump("child-inherited-1");
            int cfd = open("/proc/self/detsim_rng", O_WRONLY);
            if (cfd >= 0) { write(cfd, "0", 1); close(cfd); }
            dump("child-disabled");
            _exit(0);
        }
        waitpid(pid, NULL, 0);
        dump("parent-post");
    } else if (!strcmp(mode, "bench")) {
        int N = argc > 2 ? atoi(argv[2]) : 200000;
        if (argc > 3 && !strcmp(argv[3], "scope")) {
            int sfd = open("/proc/self/detsim_rng", O_WRONLY);
            if (sfd >= 0) { write(sfd, "1", 1); close(sfd); }
        }
        size_t sizes[] = {1, 8, 16, 32, 64};
        unsigned char buf[256];
        for (unsigned si = 0; si < 5; si++) {
            size_t sz = sizes[si];
            for (int i = 0; i < 1000; i++) getrand(buf, sz);
            uint64_t t0 = rdtsc();
            for (int i = 0; i < N; i++) getrand(buf, sz);
            uint64_t t1 = rdtsc();
            printf("getrandom(%zu): %.1f cycles/op\n", sz, (double)(t1 - t0) / N);
        }
        int ufd = open("/dev/urandom", O_RDONLY);
        if (ufd >= 0) {
            for (int i = 0; i < 1000; i++) read(ufd, buf, 16);
            uint64_t t0 = rdtsc();
            for (int i = 0; i < N; i++) read(ufd, buf, 16);
            uint64_t t1 = rdtsc();
            printf("urandom_read(16): %.1f cycles/op\n", (double)(t1 - t0) / N);
            close(ufd);
        }
        dump("bench-first");
    }
    return 0;
}

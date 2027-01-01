#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/types.h>

static long raw3(long n, long a, long b, long c) { return syscall(n, a, b, c); }
static inline unsigned long long rd(void) { unsigned int lo, hi; __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi)); return ((unsigned long long)hi << 32) | lo; }

static void one(const char *mode, long n) {
    int fd = open("/tmp/m.bin", O_RDWR | O_CREAT | O_TRUNC, 0644);
    int sv[2]; if (socketpair(AF_UNIX, SOCK_DGRAM, 0, sv) != 0) return;
    char buf[64]; memset(buf, 'x', sizeof buf); buf[63] = 0;
    char rbuf[128];
    struct timespec ts;
    struct timeval tv;
    long long acc = 0;
    unsigned long long c0 = rd(), c1;
    if (!strcmp(mode, "nop")) { for (long i = 0; i < n; i++) acc++; }
    else if (!strcmp(mode, "pwrite")) { for (long i = 0; i < n; i++) { if (pwrite(fd, buf, 8, (off_t)(i & 4095) * 32) < 0) return; acc++; } }
    else if (!strcmp(mode, "pread")) { for (long i = 0; i < n; i++) { if (pread(fd, rbuf, 8, (off_t)(i & 4095) * 32) < 0) return; acc++; } }
    else if (!strcmp(mode, "cg")) { for (long i = 0; i < n; i++) { clock_gettime(CLOCK_REALTIME, &ts); acc += ts.tv_nsec; } }
    else if (!strcmp(mode, "gtod")) { for (long i = 0; i < n; i++) { gettimeofday(&tv, 0); acc += tv.tv_usec; } }
    else if (!strcmp(mode, "gr")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 8, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr0")) { unsigned char r[256]; for (long i = 0; i < n; i++) { acc += raw3(318, (long)r, 0, 0); } }
    else if (!strcmp(mode, "gr64")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 64, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr256")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 256, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr1")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 1, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr4")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 4, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr8")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 8, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr16")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 16, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr32")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 32, 0); acc += r[0]; } }
    else if (!strcmp(mode, "gr33")) { unsigned char r[256]; for (long i = 0; i < n; i++) { raw3(318, (long)r, 33, 0); acc += r[0]; } }
    else if (!strcmp(mode, "uname")) { char b[512]; for (long i = 0; i < n; i++) { raw3(SYS_uname, (long)b, 0, 0); acc += b[0]; } }
    else if (!strcmp(mode, "sendto")) { for (long i = 0; i < n; i++) { sendto(sv[0], buf, 8, 0, NULL, 0); acc++; } }
    else if (!strcmp(mode, "sockrw")) { for (long i = 0; i < n; i++) { sendto(sv[0], buf, 8, 0, NULL, 0); recvfrom(sv[1], rbuf, sizeof rbuf, 0, NULL, NULL); acc++; } }
    else if (!strcmp(mode, "getpid")) { for (long i = 0; i < n; i++) { acc += syscall(SYS_getpid); } }
    else if (!strcmp(mode, "yield")) { for (long i = 0; i < n; i++) { syscall(SYS_sched_yield); acc++; } }
    c1 = rd();
    printf("MICRO mode=%-8s n=%ld cyc_per_op=%.1f acc=%lld\n", mode, n, (double)(c1 - c0) / (double)n, acc);
    fflush(stdout);
    close(sv[0]); close(sv[1]); close(fd);
}

int main(int argc, char **argv) {
    long n = 300000;
    if (argc > 1) n = atol(argv[1]);
    if (argc > 3 && !strcmp(argv[2], "only")) { one(argv[3], n); return 0; }
    if (argc > 3 && !strcmp(argv[2], "twice")) { one(argv[3], n); one(argv[3], n); return 0; }
    if (argc > 3 && !strcmp(argv[2], "split")) { one(argv[3], n/100); one(argv[3], n); return 0; }
    one("nop", n); one("getpid", n); one("pwrite", n); one("pread", n);
    one("cg", n); one("gtod", n); one("gr", n); one("gr0", n); one("gr1", n); one("gr4", n); one("gr8", n); one("gr16", n); one("gr32", n); one("gr33", n); one("gr64", n); one("gr256", n); one("uname", n); one("sockrw", n);
    one("yield", n);
    return 0;
}

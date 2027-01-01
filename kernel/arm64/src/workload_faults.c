/* detsim A4 fault-engine workload: exercises clock reads, disk syscalls
 * (open/write/fsync/read), socket I/O (sendto/recvfrom) and short sleeps.
 * Prints FAULTW hash over all observed return values / times / data.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/times.h>
#include <pthread.h>

#ifndef SYS_time
#define SYS_time 201
#endif

static uint64_t h = 1469598103934665603ULL;
static void mix(const void *p, size_t n) {
	const unsigned char *b = (const unsigned char *)p;
	for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; }
}

static void *rnd_thread(void *arg)
{
	unsigned long long *out = arg;
	syscall(SYS_getrandom, out, 8, 0);
	return NULL;
}

int main(void) {
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	mix(&t0, sizeof t0);

	int fd = open("/tmp/a4f", O_CREAT | O_RDWR | O_TRUNC, 0644);
	mix(&fd, sizeof fd);
	long wr = -999, fsr = -999, rd = -999;
	char buf[16];
	memset(buf, 0, sizeof buf);
	if (fd >= 0) {
		wr = write(fd, "0123456789", 10);
		fsr = fsync(fd);
		lseek(fd, 0, SEEK_SET);
		rd = read(fd, buf, 10);
		close(fd);
	}
	mix(&wr, sizeof wr); mix(&fsr, sizeof fsr); mix(&rd, sizeof rd); mix(buf, 10);

	int sv[2] = { -1, -1 };
	int sp = socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	mix(&sp, sizeof sp);
	long se = -999, re = -999;
	char sb[8]; memset(sb, 0, sizeof sb);
	if (sp == 0) {
		se = send(sv[0], "hello", 5, 0);
		re = recv(sv[1], sb, 5, 0);
		close(sv[0]); close(sv[1]);
	}
	mix(&se, sizeof se); mix(&re, sizeof re); mix(sb, 5);

	unsigned long long rnd = 0;
	pthread_t rt;
	pthread_create(&rt, NULL, rnd_thread, &rnd);
	pthread_join(rt, NULL);
	mix(&rnd, sizeof rnd);
#ifdef __aarch64__
	struct tms tms;
	long long tv = (long long)syscall(SYS_times, &tms);
#else
	long long tv = (long long)syscall(SYS_time, (void *)0);
#endif
	mix(&tv, sizeof tv);
	struct timespec req; req.tv_sec = 0; req.tv_nsec = 1000000L;
	long sl = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, (void *)0);
	mix(&sl, sizeof sl);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	mix(&t1, sizeof t1);

	printf("FAULTW hash=%016llx t0=%lld.%09ld t1=%lld.%09ld open=%d write=%ld fsync=%ld read=%ld send=%ld recv=%ld sp=%d\n",
	       (unsigned long long)h, (long long)t0.tv_sec, (long)t0.tv_nsec,
	       (long long)t1.tv_sec, (long)t1.tv_nsec, fd, wr, fsr, rd, se, re, sp);
	return 0;
}

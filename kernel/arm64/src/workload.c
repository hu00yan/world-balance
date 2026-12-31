/* detsim A4 integrated workload: 4 threads x 24 iterations.
 * Each iteration uses a timer (clock_nanosleep), clock_gettime (vDSO->syscall),
 * getrandom, times() (fmod_ret path), glibc gettimeofday (vDSO->syscall 169),
 * then claims a log slot (scheduler order).
 * Prints TRACE hash over the resulting event log.
 */
#define _GNU_SOURCE
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <time.h>
#include <sys/times.h>
#include <sys/time.h>

#define NTH 4
#define ITERS 24
#define LOGMAX (NTH * ITERS)
#ifndef SYS_time
#define SYS_time 201
#endif

struct rec {
	int thr, iter;
	long long sec, nsec;
	unsigned long long rnd;
	long long tval;
	long sret;
	long long gsec;
	long gusec;
};

static atomic_int seq;
static struct rec lg[LOGMAX];

static void *worker(void *arg)
{
	long id = (long)arg;
	int i;

	for (i = 0; i < ITERS; i++) {
		long sret = 0;
		{
			struct timespec req;
			req.tv_sec = 0;
			req.tv_nsec = 1000000L + (long)((i * 131 + id * 37) % 600) * 1000L;
			sret = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, (void *)0);
		}
		{
			volatile unsigned long spin = 0;
			for (int k = 0; k < 40000; k++)
				spin += (unsigned long)k * 2654435761UL;
		}
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		unsigned long long rnd = 0;
		long gr = syscall(SYS_getrandom, &rnd, 8, 0);
		(void)gr;
		struct tms tms; long long tv = (long long)syscall(SYS_times, &tms);
		struct timeval gtv; gettimeofday(&gtv, (void *)0);
		int slot = atomic_fetch_add(&seq, 1);
		if (slot < LOGMAX) {
			lg[slot].thr = (int)id;
			lg[slot].iter = i;
			lg[slot].sec = (long long)ts.tv_sec;
			lg[slot].nsec = (long)ts.tv_nsec;
			lg[slot].rnd = rnd;
			lg[slot].tval = tv;
			lg[slot].sret = sret;
			lg[slot].gsec = (long long)gtv.tv_sec;
			lg[slot].gusec = (long)gtv.tv_usec;
		}
		sched_yield();
	}
	return NULL;
}


static long long busybox_date(void)
{
	int p[2];
	if (pipe(p) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(p[1], 1); close(p[0]); close(p[1]);
		execl("/t_gtod", "t_gtod", (char *)0);
		_exit(127);
	}
	close(p[1]);
	char buf[64];
	memset(buf, 0, sizeof buf);
	ssize_t n = read(p[0], buf, sizeof buf - 1);
	if (n < 0) n = 0;
	buf[n] = 0;
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	return (long long)strtoll(buf, NULL, 10);
}

int main(void)
{
	pthread_t th[NTH];
	int i;
	uint64_t h = 1469598103934665603ULL;

	for (i = 0; i < NTH; i++)
		pthread_create(&th[i], NULL, worker, (void *)(long)i);
	for (i = 0; i < NTH; i++)
		pthread_join(th[i], NULL);

	int total = atomic_load(&seq);
	if (total > LOGMAX) total = LOGMAX;
	const unsigned char *b = (const unsigned char *)lg;
	for (size_t k = 0; k < (size_t)total * sizeof(struct rec); k++) {
		h ^= (uint64_t)b[k];
		h *= 1099511628211ULL;
	}
	long long dsec = busybox_date();
	{
		const unsigned char *db = (const unsigned char *)&dsec;
		for (size_t k = 0; k < sizeof(dsec); k++) {
			h ^= (uint64_t)db[k];
			h *= 1099511628211ULL;
		}
	}
	printf("TRACE n=%d hash=%016llx date=%lld\n", total, (unsigned long long)h, dsec);
	printf("REC0 thr=%d iter=%d sec=%lld nsec=%lld rnd=%016llx tv=%lld sret=%ld gtod=%lld.%06ld\n",
	       lg[0].thr, lg[0].iter, lg[0].sec, lg[0].nsec, lg[0].rnd, lg[0].tval, lg[0].sret,
	       lg[0].gsec, lg[0].gusec);
	return 0;
}

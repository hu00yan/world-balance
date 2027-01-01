/* detsim cross-arch parity workload: one source, x86_64 and arm64.
 * Uses only syscalls/interfaces hooked identically on both kernel routes:
 *   clock_gettime (113/228), gettimeofday (169/96), getrandom (278/318),
 *   clock_nanosleep, nanosleep, sched_yield/scheduler order.
 * Does NOT use time()/times() (arch-specific surface: x86 __x64_sys_time vs
 * arm64 __arm64_sys_times) nor any path/pid/stat output.
 * Prints a full event-output trace hash plus per-event-type hashes and a
 * glibc vDSO consumer (/t_gtod) value.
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
#include <sys/time.h>

#define NTH 4
#define ITERS 24
#define LOGMAX (NTH * ITERS)

struct rec {
	int thr, iter;
	long long sret;
	long long msec, mnsec;
	long long rsec, rnsec;
	long long gsec, gusec;
	unsigned long long rnd;
	int slot;
};

static atomic_int seq;
static struct rec lg[LOGMAX];

static void *worker(void *arg)
{
	long id = (long)arg;
	int i;

	for (i = 0; i < ITERS; i++) {
		struct timespec req = { 0, 1000000L + (long)((i * 131 + id * 37) % 600) * 1000L };
		long sret = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, (void *)0);
		volatile unsigned long spin = 0;
		for (int k = 0; k < 40000; k++)
			spin += (unsigned long)k * 2654435761UL;
		struct timespec ts, ts2;
		struct timeval tv;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		clock_gettime(CLOCK_REALTIME, &ts2);
		gettimeofday(&tv, (void *)0);
		unsigned long long rnd = 0;
		syscall(SYS_getrandom, &rnd, 8, 0);
		int slot = atomic_fetch_add(&seq, 1);
		if (slot < LOGMAX) {
			lg[slot].thr = (int)id;
			lg[slot].iter = i;
			lg[slot].sret = sret;
			lg[slot].msec = (long long)ts.tv_sec;
			lg[slot].mnsec = (long)ts.tv_nsec;
			lg[slot].rsec = (long long)ts2.tv_sec;
			lg[slot].rnsec = (long)ts2.tv_nsec;
			lg[slot].gsec = (long long)tv.tv_sec;
			lg[slot].gusec = (long)tv.tv_usec;
			lg[slot].rnd = rnd;
			lg[slot].slot = slot;
		}
		sched_yield();
	}
	return NULL;
}

static long long run_consumer(long long *usec_out)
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
	(void)n;
	close(p[0]);
	int st = 0;
	waitpid(pid, &st, 0);
	long long sec = 0, usec = 0;
	sscanf(buf, "%lld.%lld", &sec, &usec);
	*usec_out = usec;
	return sec;
}

static uint64_t fnv(const void *p, size_t n, uint64_t h)
{
	const unsigned char *b = (const unsigned char *)p;
	for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ULL; }
	return h;
}

int main(void)
{
	pthread_t th[NTH];
	for (int i = 0; i < NTH; i++)
		pthread_create(&th[i], NULL, worker, (void *)(long)i);
	for (int i = 0; i < NTH; i++)
		pthread_join(th[i], NULL);

	int total = atomic_load(&seq);
	if (total > LOGMAX) total = LOGMAX;

	/* post-loop relative nanosleep + clock read */
	struct timespec nreq = { 0, 250000000L };
	long nsret = syscall(SYS_nanosleep, &nreq, (void *)0);
	struct timespec after;
	clock_gettime(CLOCK_MONOTONIC, &after);

	long long cusec = 0;
	long long csec = run_consumer(&cusec);

	uint64_t h_total = 1469598103934665603ULL;
	uint64_t h_order = h_total, h_clock = h_total, h_gtod = h_total;
	uint64_t h_rand = h_total, h_sleep = h_total, h_cons = h_total;

	for (int k = 0; k < total; k++) {
		struct rec *r = &lg[k];
		h_total = fnv(r, sizeof *r, h_total);
		h_order = fnv(&r->thr, sizeof r->thr, fnv(&r->iter, sizeof r->iter, fnv(&r->slot, sizeof r->slot, h_order)));
		h_clock = fnv(&r->msec, sizeof r->msec, fnv(&r->mnsec, sizeof r->mnsec,
			  fnv(&r->rsec, sizeof r->rsec, fnv(&r->rnsec, sizeof r->rnsec, h_clock))));
		h_gtod = fnv(&r->gsec, sizeof r->gsec, fnv(&r->gusec, sizeof r->gusec, h_gtod));
		h_rand = fnv(&r->rnd, sizeof r->rnd, h_rand);
		h_sleep = fnv(&r->sret, sizeof r->sret, h_sleep);
	}
	h_sleep = fnv(&nsret, sizeof nsret, h_sleep);
	h_sleep = fnv(&after.tv_sec, sizeof after.tv_sec, fnv(&after.tv_nsec, sizeof after.tv_nsec, h_sleep));
	h_total = fnv(&nsret, sizeof nsret, h_total);
	h_total = fnv(&after.tv_sec, sizeof after.tv_sec, fnv(&after.tv_nsec, sizeof after.tv_nsec, h_total));
	h_cons = fnv(&csec, sizeof csec, fnv(&cusec, sizeof cusec, h_cons));
	h_total = fnv(&csec, sizeof csec, fnv(&cusec, sizeof cusec, h_total));

	printf("PARITY total=%d hash=%016llx h_order=%016llx h_clock=%016llx "
	       "h_gtod=%016llx h_rand=%016llx h_sleep=%016llx h_cons=%016llx "
	       "cons=%lld.%06lld after=%lld.%09ld\n",
	       total, (unsigned long long)h_total, (unsigned long long)h_order,
	       (unsigned long long)h_clock, (unsigned long long)h_gtod,
	       (unsigned long long)h_rand, (unsigned long long)h_sleep,
	       (unsigned long long)h_cons, csec, cusec,
	       (long long)after.tv_sec, (long)after.tv_nsec);
	printf("PREC0 thr=%d iter=%d sret=%lld mono=%lld.%09lld real=%lld.%09lld "
	       "gtod=%lld.%06lld rnd=%016llx slot=%d\n",
	       lg[0].thr, lg[0].iter, lg[0].sret, lg[0].msec, lg[0].mnsec,
	       lg[0].rsec, lg[0].rnsec, lg[0].gsec, lg[0].gusec,
	       lg[0].rnd, lg[0].slot);
	return 0;
}

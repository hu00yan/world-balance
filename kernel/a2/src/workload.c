/* detsim A2 contention workload: N threads each atomic-fetch-add a shared
 * counter, record their own tid at the claimed slot, then sched_yield().
 * Output is a hash of the resulting ordering of the 4 threads.
 * Usage: workload [nthreads=4] [iters=200]
 */
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/prctl.h>

#define MAXLOG 8192

static atomic_int seq;
static int logbuf[MAXLOG];
static int NITER = 200;
static pthread_barrier_t bar;

static void *worker(void *arg)
{
	long id = (long)arg;
	char name[16];
	int i;

	snprintf(name, sizeof(name), "w%ld", id);
	prctl(PR_SET_NAME, name, 0, 0, 0);
	pthread_barrier_wait(&bar);
	for (i = 0; i < NITER; i++) {
		int slot = atomic_fetch_add(&seq, 1);
		if (slot < MAXLOG)
			logbuf[slot] = (int)id;
		sched_yield();
	}
	return NULL;
}

int main(int argc, char **argv)
{
	int nthreads = 4, i;
	pthread_t th[64];
	uint64_t h = 1469598103934665603ULL;
	int total;

	if (argc > 1)
		nthreads = atoi(argv[1]);
	if (argc > 2)
		NITER = atoi(argv[2]);
	if (nthreads > 64)
		nthreads = 64;

	pthread_barrier_init(&bar, NULL, nthreads + 1);
	for (i = 0; i < nthreads; i++)
		pthread_create(&th[i], NULL, worker, (void *)(long)i);
	pthread_barrier_wait(&bar);
	for (i = 0; i < nthreads; i++)
		pthread_join(th[i], NULL);

	total = atomic_load(&seq);
	if (total > MAXLOG)
		total = MAXLOG;
	for (i = 0; i < total; i++) {
		h ^= (uint64_t)(logbuf[i] + 1);
		h *= 1099511628211ULL;
	}
	printf("TRACE n=%d hash=%016llx first=", total, (unsigned long long)h);
	for (i = 0; i < total && i < 48; i++)
		printf("%d", logbuf[i]);
	printf("\n");
	return 0;
}

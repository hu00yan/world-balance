/* detsim MT workload: general concurrent workload exercising
 *   - pthread condvar + mutex bounded queue (1 producer, 2 consumers)
 *   - pthread mutex contention held across sched_yield
 *   - raw futex lock (FUTEX_WAIT_PRIVATE / FUTEX_WAKE_PRIVATE)
 *   - racy non-atomic shared counter with per-iteration yields
 *   - virtual clock_nanosleep sleeper
 * Every log event also reads clock_gettime / getrandom / time(), so the A4
 * clock+RNG effects are folded into the trace.  Prints TRACE hash + the first
 * 32 interleaving tokens.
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
#include <sys/prctl.h>
#include <time.h>
#include <sys/time.h>
#include <sys/times.h>
#include <linux/futex.h>

#ifndef SYS_time
#define SYS_time 201
#endif

#define LOGMAX 1024
#define NITEMS 24

struct rec {
	int kind, tid, iter;
	long long sec, nsec;
	unsigned long long rnd;
	long long tval;
	long long gsec;
	long gusec;
};
static atomic_int seq;
static struct rec lg[LOGMAX];

static void log_event(int kind, int tid, int iter)
{
	struct rec r;
	struct timespec ts;
	unsigned long long rnd = 0;
	long long tv;
	struct tms tms;
	struct timeval gtv;
	int slot;

	memset(&r, 0, sizeof r);
	clock_gettime(CLOCK_MONOTONIC, &ts);
	syscall(SYS_getrandom, &rnd, 8, 0);
	/* arm64 has no time(2) syscall; the fmod_ret hook targets __arm64_sys_times */
#ifdef __aarch64__
	tv = (long long)syscall(SYS_times, &tms);
#else
	(void)tms;
	tv = (long long)syscall(SYS_time, (void *)0);
#endif
	gettimeofday(&gtv, (void *)0);
	r.kind = kind; r.tid = tid; r.iter = iter;
	r.sec = ts.tv_sec; r.nsec = ts.tv_nsec;
	r.rnd = rnd; r.tval = tv;
	r.gsec = (long long)gtv.tv_sec; r.gusec = (long)gtv.tv_usec;
	slot = atomic_fetch_add(&seq, 1);
	if (slot < LOGMAX) lg[slot] = r;
}

static void setname(const char *s) { prctl(PR_SET_NAME, s, 0, 0, 0); }

/* 1. condvar bounded queue: 1 producer, 2 consumers */
static pthread_mutex_t q_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t q_ne = PTHREAD_COND_INITIALIZER;
static pthread_cond_t q_nf = PTHREAD_COND_INITIALIZER;
static int qbuf[4], qin, qout, qcnt;

static void *producer(void *a)
{
	int i;
	(void)a;
	setname("prod");
	for (i = 0; i < NITEMS; i++) {
		pthread_mutex_lock(&q_mu);
		while (qcnt == 4)
			pthread_cond_wait(&q_nf, &q_mu);
		qbuf[qin] = i; qin = (qin + 1) % 4; qcnt++;
		pthread_cond_signal(&q_ne);
		log_event(10, 0, i);
		pthread_mutex_unlock(&q_mu);
		sched_yield();
	}
	return NULL;
}

static void *consumer(void *a)
{
	long id = (long)a;
	char nm[16];
	int i;
	snprintf(nm, sizeof nm, "cons%ld", id);
	setname(nm);
	for (i = 0; i < NITEMS / 2; i++) {
		int v;
		pthread_mutex_lock(&q_mu);
		while (qcnt == 0)
			pthread_cond_wait(&q_ne, &q_mu);
		v = qbuf[qout]; qout = (qout + 1) % 4; qcnt--;
		pthread_cond_signal(&q_nf);
		log_event(11, (int)id, v);
		pthread_mutex_unlock(&q_mu);
		sched_yield();
	}
	return NULL;
}

/* 2. mutex contention, lock held across a yield */
static pthread_mutex_t m_mu = PTHREAD_MUTEX_INITIALIZER;
static int m_count;
static void *mutex_worker(void *a)
{
	long id = (long)a;
	char nm[16];
	int i;
	snprintf(nm, sizeof nm, "m%ld", id);
	setname(nm);
	for (i = 0; i < 16; i++) {
		pthread_mutex_lock(&m_mu);
		m_count++;
		log_event(20, (int)id, i);
		sched_yield();
		pthread_mutex_unlock(&m_mu);
		sched_yield();
	}
	return NULL;
}

/* 3. raw futex lock */
static _Atomic int flk;
static int f_count;
static void futex_lock(_Atomic int *l)
{
	for (;;) {
		int e = 0;
		if (atomic_compare_exchange_strong(l, &e, 1))
			return;
		syscall(SYS_futex, (int *)l, FUTEX_WAIT_PRIVATE, 1, NULL, NULL, 0);
	}
}
static void futex_unlock(_Atomic int *l)
{
	atomic_store(l, 0);
	syscall(SYS_futex, (int *)l, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
}
static void *futex_worker(void *a)
{
	long id = (long)a;
	char nm[16];
	int i;
	snprintf(nm, sizeof nm, "f%ld", id);
	setname(nm);
	for (i = 0; i < 16; i++) {
		futex_lock(&flk);
		f_count++;
		log_event(30, (int)id, i);
		sched_yield();
		futex_unlock(&flk);
		sched_yield();
	}
	return NULL;
}

/* 4. racy non-atomic RMW with yields */
static volatile uint64_t racy_acc = 1;
static uint64_t racy_h[2];
static void *racy_worker(void *a)
{
	long id = (long)a;
	char nm[16];
	uint64_t h = 1469598103934665603ULL ^ (uint64_t)id;
	int i;
	snprintf(nm, sizeof nm, "r%ld", id);
	setname(nm);
	for (i = 0; i < 64; i++) {
		uint64_t v = racy_acc;
		h = (h ^ v) * 1099511628211ULL;
		racy_acc = v + (uint64_t)(i & 7) + 1;
		if ((i & 7) == 7)
			log_event(40, (int)id, i);
		sched_yield();
	}
	racy_h[id] = h;
	return NULL;
}

/* 5. virtual-nanosleep sleeper */
static void *sleeper(void *a)
{
	int i;
	(void)a;
	setname("slp");
	for (i = 0; i < 8; i++) {
		struct timespec req;
		req.tv_sec = 0;
		req.tv_nsec = 1000000L + i * 100000L;
		syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, (void *)0);
		log_event(50, 0, i);
		sched_yield();
	}
	return NULL;
}

int main(void)
{
	cpu_set_t set;
	pthread_t th[16];
	int n = 0, i, total, p;
	uint64_t h = 1469598103934665603ULL, oh = 1469598103934665603ULL, tail[4];
	uint64_t hc = 1469598103934665603ULL, hr = 1469598103934665603ULL, ht = 1469598103934665603ULL;
	const unsigned char *b, *tb;
	char ord[128];

	CPU_ZERO(&set); CPU_SET(0, &set);
	sched_setaffinity(0, sizeof set, &set);

	pthread_create(&th[n++], NULL, producer, 0);
	pthread_create(&th[n++], NULL, consumer, (void *)1);
	pthread_create(&th[n++], NULL, consumer, (void *)2);
	for (long j = 0; j < 4; j++)
		pthread_create(&th[n++], NULL, mutex_worker, (void *)j);
	for (long j = 0; j < 2; j++)
		pthread_create(&th[n++], NULL, futex_worker, (void *)j);
	for (long j = 0; j < 2; j++)
		pthread_create(&th[n++], NULL, racy_worker, (void *)j);
	pthread_create(&th[n++], NULL, sleeper, 0);
	for (i = 0; i < n; i++)
		pthread_join(th[i], NULL);

	total = atomic_load(&seq);
	if (total > LOGMAX) total = LOGMAX;
	b = (const unsigned char *)lg;
	for (size_t k = 0; k < (size_t)total * sizeof(struct rec); k++) {
		h ^= b[k];
		h *= 1099511628211ULL;
	}
	tail[0] = (uint64_t)m_count;
	tail[1] = (uint64_t)f_count;
	tail[2] = racy_acc;
	tail[3] = racy_h[0] ^ racy_h[1];
	tb = (const unsigned char *)tail;
	for (size_t k = 0; k < sizeof tail; k++) {
		h ^= tb[k];
		h *= 1099511628211ULL;
	}
	for (i = 0; i < total; i++) {
		hc = (hc ^ (uint64_t)lg[i].sec) * 1099511628211ULL;
		hc = (hc ^ (uint64_t)lg[i].nsec) * 1099511628211ULL;
		hr = (hr ^ lg[i].rnd) * 1099511628211ULL;
		ht = (ht ^ (uint64_t)lg[i].tval) * 1099511628211ULL;
	}
	p = 0;
	for (i = 0; i < 32 && i < total; i++) {
		char c = 'A' + (lg[i].kind % 10) * 2 + (lg[i].tid & 1);
		ord[p++] = c;
	}
	ord[p] = 0;
	for (i = 0; i < total; i++) {
		uint32_t k = (uint32_t)lg[i].kind * 100 + (uint32_t)lg[i].tid * 10 + (uint32_t)(lg[i].iter & 15);
		oh = (oh ^ k) * 1099511628211ULL;
	}
	printf("TRACE n=%d hash=%016llx oh=%016llx ord=%s m=%d f=%d acc=%llu rh=%016llx\n", total,
	       (unsigned long long)h, (unsigned long long)oh, ord, m_count, f_count,
	       (unsigned long long)racy_acc,
	       (unsigned long long)(racy_h[0] ^ racy_h[1]));
	printf("SUB hc=%016llx hr=%016llx ht=%016llx\n",
	       (unsigned long long)hc, (unsigned long long)hr, (unsigned long long)ht);
	{
		char sq[LOGMAX * 2 + 1];
		int q = 0;
		for (i = 0; i < total; i++)
			q += snprintf(sq + q, 3, "%02x", lg[i].kind * 4 + (lg[i].tid & 3));
		printf("SEQ %s\n", sq);
	}
	return 0;
}

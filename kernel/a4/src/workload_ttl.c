/* detsim A4 TTL-expiry workload (TMR-1): verifies that skipped sleeps advance
 * the virtual clock and that a virtual TTL expires deterministically.
 *  - relative clock_nanosleep(100ms) loop until a 60s virtual deadline expires
 *  - relative nanosleep(250ms) advances clock by >= 250ms
 *  - absolute clock_nanosleep(TIMER_ABSTIME) advances clock to the deadline
 * If the virtual clock never advances (skip without advance) the loop hits the
 * guard and prints TTL ok=0 (exit 42).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <time.h>
#include "../../../shared/vclock_core.h"

#ifndef SYS_nanosleep
#define SYS_nanosleep 35
#endif
#ifndef SYS_clock_nanosleep
#define SYS_clock_nanosleep 230
#endif
#ifndef TIMER_ABSTIME
#define TIMER_ABSTIME 1
#endif

static uint64_t h = 1469598103934665603ULL;
static void mix(const void *p, size_t n) {
	const unsigned char *b = (const unsigned char *)p;
	for (size_t i = 0; i < n; i++) {
		h ^= b[i];
		h *= 1099511628211ULL;
	}
}
static int ge(const struct timespec *a, const struct timespec *b) {
	return vc_ge((uint64_t)a->tv_sec, (uint64_t)a->tv_nsec,
	             (uint64_t)b->tv_sec, (uint64_t)b->tv_nsec);
}

int main(void) {
	struct timespec t0, now, deadline;
	long loops = 0;
	int bad = 0;

	if (clock_gettime(CLOCK_MONOTONIC, &t0) != 0) return 2;
	mix(&t0, sizeof t0);
	deadline = t0;
	deadline.tv_sec += 60;

	while (loops < 10000) {
		struct timespec req;
		req.tv_sec = 0;
		req.tv_nsec = 100000000L;
		long r = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, 0, &req, (void *)0);
		if (r != 0) bad++;
		if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) bad++;
		mix(&now, sizeof now);
		mix(&r, sizeof r);
		loops++;
		if (ge(&now, &deadline)) break;
	}
	int expired = ge(&now, &deadline);
	if (!expired) {
		printf("TTL ok=0 loops=%ld bad=%d hash=%016llx\n",
		       loops, bad, (unsigned long long)h);
		return 42;
	}

	/* relative nanosleep(250ms) */
	struct timespec ns_before, ns_after;
	clock_gettime(CLOCK_MONOTONIC, &ns_before);
	struct timespec nsreq;
	nsreq.tv_sec = 0;
	nsreq.tv_nsec = 250000000L;
	long rn = syscall(SYS_nanosleep, &nsreq, (void *)0);
	if (rn != 0) bad++;
	clock_gettime(CLOCK_MONOTONIC, &ns_after);
	mix(&ns_before, sizeof ns_before);
	mix(&ns_after, sizeof ns_after);
	mix(&rn, sizeof rn);
	struct timespec expect_ns = ns_before;
	uint64_t exp_ns = vc_sleep_rel((uint64_t)ns_before.tv_sec * 1000000000ULL +
	                               (uint64_t)ns_before.tv_nsec,
	                               0, 250000000ULL);
	expect_ns.tv_sec = (time_t)(exp_ns / 1000000000ULL);
	expect_ns.tv_nsec = (long)(exp_ns % 1000000000ULL);
	int ns_ok = ge(&ns_after, &expect_ns);

	/* absolute clock_nanosleep(TIMER_ABSTIME) to now + 1.5s */
	clock_gettime(CLOCK_MONOTONIC, &now);
	struct timespec abs_dl = now;
	uint64_t adl = vc_sleep_abs((uint64_t)now.tv_sec * 1000000000ULL +
	                            (uint64_t)now.tv_nsec,
	                            vc_abs_deadline(1, 500000000ULL) +
	                            (uint64_t)now.tv_sec * 1000000000ULL +
	                            (uint64_t)now.tv_nsec);
	abs_dl.tv_sec = (time_t)(adl / 1000000000ULL);
	abs_dl.tv_nsec = (long)(adl % 1000000000ULL);
	long ra = syscall(SYS_clock_nanosleep, CLOCK_MONOTONIC, TIMER_ABSTIME, &abs_dl, (void *)0);
	if (ra != 0) bad++;
	struct timespec after_abs;
	clock_gettime(CLOCK_MONOTONIC, &after_abs);
	mix(&abs_dl, sizeof abs_dl);
	mix(&after_abs, sizeof after_abs);
	mix(&ra, sizeof ra);
	int abs_ok = ge(&after_abs, &abs_dl);

	int ok = expired && ns_ok && abs_ok && bad == 0;
	printf("TTL ok=%d loops=%ld bad=%d ns_ok=%d abs_ok=%d hash=%016llx\n",
	       ok, loops, bad, ns_ok, abs_ok, (unsigned long long)h);
	return ok ? 0 : 43;
}

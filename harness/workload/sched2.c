/* sched2.c — two-thread contention workload for the serial scheduler.
 * Each thread takes a mutex, bumps a shared counter and appends its tag to a
 * shared log; the log order is the interleaving the seed's sched.pick picks.
 * Prints "LOG <tags> counter=<n>".
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sched.h>

static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static int counter = 0;
static char logbuf[64];
static int logn = 0;

static void *worker(void *arg) {
    int id = (int)(long)arg;
    for (int i = 0; i < 6; i++) {
        pthread_mutex_lock(&mu);
        counter++;
        if (logn < (int)sizeof logbuf - 1) logbuf[logn++] = (char)('A' + id);
        pthread_mutex_unlock(&mu);
        sched_yield();
    }
    return NULL;
}

int main(void) {
    pthread_t th[2];
    for (long i = 0; i < 2; i++) pthread_create(&th[i], NULL, worker, (void *)i);
    for (int i = 0; i < 2; i++) pthread_join(th[i], NULL);
    logbuf[logn] = 0;
    printf("LOG %s counter=%d\n", logbuf, counter);
    return 0;
}

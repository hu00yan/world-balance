#include <pthread.h>
#include <stdio.h>
#include <unistd.h>
#include <sys/syscall.h>
static void *worker(void *arg) {
    long i = (long)arg;
    long tid = (long)syscall(SYS_gettid);
    return (void *)(tid * 100 + i);
}
int main(void) {
    pthread_t t[3];
    unsigned long sum = 0;
    for (long i = 0; i < 3; i++) pthread_create(&t[i], 0, worker, (void *)i);
    for (int i = 0; i < 3; i++) { void *r; pthread_join(t[i], &r); sum += (unsigned long)(long)r; }
    printf("threads=%lu\n", sum);
    return 0;
}

#include <stdio.h>
#include <unistd.h>
#include <sys/syscall.h>
int main(void) {
    printf("pid=%ld ppid=%ld tid=%ld\n", (long)getpid(), (long)getppid(), (long)syscall(SYS_gettid));
    return 0;
}

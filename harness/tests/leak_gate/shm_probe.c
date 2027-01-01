#include <stdio.h>
#include <sys/ipc.h>
#include <sys/shm.h>
int main(void) {
    int id = shmget(IPC_PRIVATE, 4096, IPC_CREAT | 0600);
    void *p = id >= 0 ? shmat(id, 0, 0) : (void *)-1;
    printf("id=%d shmat=%d\n", id, p != (void *)-1);
    if (p != (void *)-1) shmdt(p);
    if (id >= 0) shmctl(id, IPC_RMID, 0);
    return 0;
}

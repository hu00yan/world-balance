#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>
int main(void) {
    void *p = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    void *b = sbrk(0);
    printf("mmap=%d brk=%d\n", p != MAP_FAILED, b != (void *)-1);
    if (p != MAP_FAILED) munmap(p, 4096);
    return 0;
}

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/random.h>
#include <sys/auxv.h>
static unsigned long long hash(const unsigned char *b, int n) {
    unsigned long long h = 0xcbf29ce484222325ULL;
    for (int i = 0; i < n; i++) { h ^= b[i]; h *= 0x100000001b3ULL; }
    return h;
}
int main(void) {
    unsigned char a[16], b[16], *p;
    ssize_t r = getrandom(a, sizeof a, 0);
    int fd = open("/dev/urandom", O_RDONLY);
    ssize_t n = read(fd, b, sizeof b);
    close(fd);
    p = (unsigned char *)getauxval(AT_RANDOM);
    printf("getrandom=%zd:%016llx urandom=%zd:%016llx atrandom=%016llx\n",
           r, hash(a, 16), n, hash(b, 16), p ? hash(p, 16) : 0ULL);
    return 0;
}

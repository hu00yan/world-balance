#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
static int read_ok(const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    char b[4096];
    ssize_t n = read(fd, b, sizeof b);
    close(fd);
    return n > 0;
}
int main(void) {
    printf("stat=%d meminfo=%d\n", read_ok("/proc/self/stat"), read_ok("/proc/meminfo"));
    return 0;
}

#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
int main(void) {
    char b[4096];
    int ok = getcwd(b, sizeof b) != 0;
    int fd = open(".", O_RDONLY);
    int fd2 = openat(AT_FDCWD, ".", O_RDONLY);
    printf("cwd=%d dot=%d dotat=%d\n", ok, fd >= 0, fd2 >= 0);
    if (fd >= 0) close(fd);
    if (fd2 >= 0) close(fd2);
    return 0;
}

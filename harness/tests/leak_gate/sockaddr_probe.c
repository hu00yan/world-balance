#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
int main(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    struct sockaddr_un sa;
    sa.sun_family = AF_UNIX;
    strcpy(sa.sun_path, "/tmp/wb-leak-gate-no-such.sock");
    int r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
    printf("connect=%d errno=%d\n", r, errno);
    close(fd);
    return 0;
}

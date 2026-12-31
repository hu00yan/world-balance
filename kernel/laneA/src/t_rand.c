#include <stdio.h>
#include <sys/random.h>
#include <unistd.h>

int main(void) {
    unsigned char b[16];
    for (int i = 0; i < 3; i++) {
        long r = getrandom(b, sizeof b, 0);
        printf("getrandom(%ld): ", r);
        for (unsigned j = 0; j < sizeof b; j++) printf("%02x", b[j]);
        printf("\n");
    }
    return 0;
}

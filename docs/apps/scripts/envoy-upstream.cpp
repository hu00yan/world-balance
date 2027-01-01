#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <string>
int main() {
  int s = socket(AF_INET, SOCK_STREAM, 0);
  int one = 1;
  setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  sockaddr_in a{};
  a.sin_family = AF_INET;
  a.sin_port = htons(28080);
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (bind(s, (sockaddr*)&a, sizeof a) || listen(s, 16)) { perror("bind"); return 1; }
  int n = 0;
  for (;;) {
    int c = accept(s, nullptr, nullptr);
    if (c < 0) break;
    char buf[4096];
    ssize_t r = recv(c, buf, sizeof buf, 0);
    (void)r;
    char body[64];
    int bl = snprintf(body, sizeof body, "hello-%d", n++);
    char resp[512];
    int rl = snprintf(resp, sizeof resp, "HTTP/1.1 200 OK\r\ncontent-length: %d\r\nconnection: close\r\n\r\n%s", bl, body);
    send(c, resp, rl, 0);
    close(c);
  }
  return 0;
}

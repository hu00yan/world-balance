#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
static uint64_t fnv(const char* p, size_t n, uint64_t h = 1469598103934665603ULL) {
  for (size_t i = 0; i < n; i++) { h ^= (unsigned char)p[i]; h *= 1099511628211ULL; }
  return h;
}
int main(int argc, char** argv) {
  int N = argc > 1 ? atoi(argv[1]) : 8;
  uint64_t h = 1469598103934665603ULL;
  int ok = 0;
  for (int i = 0; i < N; i++) {
    int c = -1;
    for (int t = 0; t < 200 && c < 0; t++) {
      c = socket(AF_INET, SOCK_STREAM, 0);
      sockaddr_in a{};
      a.sin_family = AF_INET; a.sin_port = htons(29000); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      if (connect(c, (sockaddr*)&a, sizeof a)) { close(c); c = -1; usleep(1000); }
    }
    if (c < 0) { printf("connect failed at %d\n", i); return 1; }
    const char* req = "GET / HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    send(c, req, strlen(req), 0);
    char buf[4096];
    ssize_t r; std::string resp;
    while ((r = recv(c, buf, sizeof buf, 0)) > 0) resp.append(buf, r);
    close(c);
    size_t b = resp.find("\r\n\r\n");
    std::string body = b == std::string::npos ? resp : resp.substr(b + 4);
    h = fnv(body.data(), body.size(), h);
    if (body.rfind("hello-", 0) == 0) ok++;
  }
  printf("CLIENT ok=%d/%d hash=%016llx\n", ok, N, (unsigned long long)h);
  fflush(stdout);
  if (argc > 2) {
    int p = atoi(argv[2]);
    {
      int c3 = socket(AF_INET, SOCK_STREAM, 0);
      sockaddr_in a3{};
      a3.sin_family = AF_INET; a3.sin_port = htons(p); a3.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      if (connect(c3, (sockaddr*)&a3, sizeof a3) == 0) {
        const char* req2 = "GET /stats HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        send(c3, req2, strlen(req2), 0);
        char b2[4096]; ssize_t r2; std::string st;
        while ((r2 = recv(c3, b2, sizeof b2, 0)) > 0) st.append(b2, r2);
        uint64_t sh = 1469598103934665603ULL; int sl = 0;
        size_t pos = 0;
        while (pos < st.size()) {
          size_t nl = st.find('\n', pos);
          if (nl == std::string::npos) nl = st.size();
          std::string line = st.substr(pos, nl - pos);
          pos = nl + 1;
          if (line.rfind("http.ingress_http.", 0) == 0 || line.rfind("cluster.upstream.", 0) == 0 || line.rfind("listener.", 0) == 0) {
            sh = fnv(line.data(), line.size(), sh); sl++;
          }
        }
        printf("ENVOY_STATS lines=%d hash=%016llx\n", sl, (unsigned long long)sh);
        fflush(stdout);
      }
      close(c3);
    }
    int c2 = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a2{};
    a2.sin_family = AF_INET; a2.sin_port = htons(p); a2.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(c2, (sockaddr*)&a2, sizeof a2) == 0) {
      const char* req = "POST /quitquitquit HTTP/1.1\r\nHost: localhost\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
      send(c2, req, strlen(req), 0);
      char b[256]; recv(c2, b, sizeof b, 0);
    }
    close(c2);
  }
  return ok == N ? 0 : 1;
}

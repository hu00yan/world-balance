// TiDB SQL workload: DDL, inserts, transaction, delete, readback and an FNV hash of the rows.
// Usage: tidb-wbsql [dsn] [seed]   (dsn format: user@tcp(host:port)/...)
#include <arpa/inet.h>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <netinet/in.h>
#include <string>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

#include "../../../tools/wb_util.hpp"

static uint64_t splitmix64(uint64_t x) {
    x += 0x9e3779b97f4a7c15ULL;
    uint64_t z = x;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
}

static uint64_t fnv_add(uint64_t h, const std::string& s) {
    for (unsigned char c : s) {
        h ^= (uint64_t)c;
        h *= 0x100000001b3ULL;
    }
    h ^= '\n';
    h *= 0x100000001b3ULL;
    return h;
}

// Minimal MySQL text-protocol client (handshake v10 + COM_QUERY), enough for this workload.
struct MySql {
    int fd = -1;
    uint32_t seq = 0;
    bool read_packet(std::vector<unsigned char>& payload) {
        unsigned char hdr[4];
        size_t got = 0;
        while (got < 4) {
            ssize_t n = recv(fd, hdr + got, 4 - got, 0);
            if (n <= 0) return false;
            got += (size_t)n;
        }
        uint32_t len = (uint32_t)hdr[0] | ((uint32_t)hdr[1] << 8) | ((uint32_t)hdr[2] << 16);
        seq = hdr[3] + 1;
        payload.assign(len, 0);
        size_t off = 0;
        while (off < len) {
            ssize_t n = recv(fd, payload.data() + off, len - off, 0);
            if (n <= 0) return false;
            off += (size_t)n;
        }
        return true;
    }
    bool write_packet(const std::vector<unsigned char>& payload) {
        std::vector<unsigned char> out(4 + payload.size());
        out[0] = (unsigned char)(payload.size() & 0xff);
        out[1] = (unsigned char)((payload.size() >> 8) & 0xff);
        out[2] = (unsigned char)((payload.size() >> 16) & 0xff);
        out[3] = (unsigned char)(seq & 0xff);
        if (!payload.empty()) std::memcpy(out.data() + 4, payload.data(), payload.size());
        size_t off = 0;
        while (off < out.size()) {
            ssize_t n = send(fd, out.data() + off, out.size() - off, 0);
            if (n <= 0) return false;
            off += (size_t)n;
        }
        seq++;
        return true;
    }
    static uint64_t lenenc(const std::vector<unsigned char>& p, size_t& i) {
        unsigned char c = p[i++];
        if (c < 0xfb) return c;
        if (c == 0xfc) { uint64_t v = p[i] | ((uint64_t)p[i + 1] << 8); i += 2; return v; }
        if (c == 0xfd) { uint64_t v = p[i] | ((uint64_t)p[i + 1] << 8) | ((uint64_t)p[i + 2] << 16); i += 3; return v; }
        uint64_t v = 0;
        for (int k = 0; k < 8; k++) v |= (uint64_t)p[i + k] << (8 * k);
        i += 8;
        return v;
    }
    static std::string lenenc_str(const std::vector<unsigned char>& p, size_t& i) {
        uint64_t n = lenenc(p, i);
        std::string s((const char*)p.data() + i, (size_t)n);
        i += (size_t)n;
        return s;
    }
    bool connect(const std::string& host, int port) {
        struct addrinfo hints;
        std::memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* res = nullptr;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0) return false;
        fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd < 0) { freeaddrinfo(res); return false; }
        struct timeval tv = {20, 0};
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (::connect(fd, res->ai_addr, res->ai_addrlen) != 0) { freeaddrinfo(res); close(fd); fd = -1; return false; }
        freeaddrinfo(res);
        std::vector<unsigned char> p;
        if (!read_packet(p) || p.size() < 30 || p[0] != 10) return false;
        seq = 1;
        // client handshake: CLIENT_PROTOCOL_41 | CLIENT_SECURE_CONNECTION | CLIENT_PLUGIN_AUTH | CLIENT_LONG_PASSWORD
        uint32_t caps = 0x00000200u | 0x00008000u | 0x00080000u | 0x00000001u;
        std::vector<unsigned char> out;
        auto put32 = [&](uint32_t v) {
            out.push_back((unsigned char)(v & 0xff));
            out.push_back((unsigned char)((v >> 8) & 0xff));
            out.push_back((unsigned char)((v >> 16) & 0xff));
            out.push_back((unsigned char)((v >> 24) & 0xff));
        };
        put32(caps);
        put32(16 * 1024 * 1024);
        out.push_back(45);  // utf8mb4
        for (int i = 0; i < 23; i++) out.push_back(0);
        out.push_back('r');
        out.push_back('o');
        out.push_back('o');
        out.push_back('t');
        out.push_back(0);
        out.push_back(0);  // empty auth response (mysql_native_password, no password)
        if (!write_packet(out)) return false;
        std::vector<unsigned char> reply;
        if (!read_packet(reply)) return false;
        if (!reply.empty() && reply[0] == 0xfe) {  // auth switch
            if (!write_packet({})) return false;
            if (!read_packet(reply)) return false;
        }
        return !reply.empty() && reply[0] == 0x00;
    }
    // Runs a query; OK packet leaves out empty and returns true; result sets fill rows.
    bool query(const std::string& sql, std::vector<std::vector<std::string>>* rows = nullptr) {
        std::vector<unsigned char> pkt;
        pkt.push_back(0x03);
        pkt.insert(pkt.end(), sql.begin(), sql.end());
        seq = 0;
        if (!write_packet(pkt)) return false;
        std::vector<unsigned char> p;
        if (!read_packet(p)) return false;
        if (!p.empty() && p[0] == 0xff) {
            std::fprintf(stderr, "SQL error: %s\n", p.size() > 9 ? std::string((const char*)p.data() + 9, p.size() - 9).c_str() : "");
            return false;
        }
        if (!p.empty() && p[0] == 0x00) return true;
        if (rows == nullptr) {
            // drain the result set
            while (read_packet(p)) {
                if (!p.empty() && p[0] == 0xfe && p.size() < 9) break;
                if (!p.empty() && p[0] == 0xff) return false;
            }
            return true;
        }
        size_t i = 0;
        uint64_t ncols = lenenc(p, i);
        for (uint64_t c = 0; c < ncols; c++) {
            std::vector<unsigned char> col;
            if (!read_packet(col)) return false;
        }
        std::vector<unsigned char> sep;
        if (!read_packet(sep)) return false;
        while (read_packet(p)) {
            if (!p.empty() && p[0] == 0xfe && p.size() < 9) break;
            if (!p.empty() && p[0] == 0xff) return false;
            std::vector<std::string> row;
            size_t j = 0;
            for (uint64_t c = 0; c < ncols; c++) {
                if (j < p.size() && p[j] == 0xfb) { j++; row.push_back("NULL"); continue; }
                row.push_back(lenenc_str(p, j));
            }
            rows->push_back(row);
        }
        return true;
    }
    void close_conn() {
        if (fd >= 0) close(fd);
        fd = -1;
    }
};

struct DSN { std::string user, host; int port = 4000; };

static DSN parse_dsn(const std::string& dsn) {
    DSN d;
    size_t at = dsn.find('@');
    d.user = at == std::string::npos ? "root" : dsn.substr(0, at);
    size_t lp = dsn.find("tcp(");
    std::string hp;
    if (lp != std::string::npos) {
        size_t start = lp + 4;
        size_t close = dsn.find(')', start);
        hp = dsn.substr(start, close == std::string::npos ? std::string::npos : close - start);
    } else {
        size_t sl = dsn.find('/');
        hp = dsn.substr(0, sl == std::string::npos ? dsn.size() : sl);
    }
    size_t colon = hp.rfind(':');
    if (colon != std::string::npos) {
        d.host = hp.substr(0, colon);
        d.port = std::atoi(hp.substr(colon + 1).c_str());
    } else {
        d.host = hp;
    }
    if (d.host.empty()) d.host = "127.0.0.1";
    return d;
}

int main(int argc, char** argv) {
    std::string dsn = "root@tcp(127.0.0.1:4000)/?timeout=10s&readTimeout=20s&writeTimeout=20s";
    if (argc > 1) dsn = argv[1];
    uint64_t seed = 7;
    if (argc > 2) seed = std::strtoull(argv[2], nullptr, 10);
    DSN d = parse_dsn(dsn);

    MySql db;
    bool ready = false;
    for (int i = 0; i < 20000 && !ready; i++) {
        if (db.fd >= 0) db.close_conn();
        ready = db.connect(d.host, d.port);
        if (!ready) usleep(500000);
    }
    if (!ready) { std::printf("SQL_ERR ping timeout\n"); return 1; }
    std::printf("SQL_READY\n");
    std::fflush(stdout);

    auto must = [&](bool ok) {
        if (!ok) { std::printf("SQL_ERR query failed\n"); std::exit(1); }
    };
    must(db.query("DROP DATABASE IF EXISTS wb"));
    must(db.query("CREATE DATABASE wb"));
    must(db.query("USE wb"));
    must(db.query("CREATE TABLE t (id INT PRIMARY KEY, k VARCHAR(32), v BIGINT)"));
    for (int i = 0; i < 64; i++) {
        uint64_t x = splitmix64(seed + (uint64_t)i);
        char sql[256];
        std::snprintf(sql, sizeof sql, "INSERT INTO t VALUES (%d,'k%02d',%lld)", i, i % 16,
                      (long long)(int64_t)(x >> 2));
        must(db.query(sql));
    }
    must(db.query("BEGIN"));
    for (int i = 0; i < 16; i++) {
        char sql[128];
        std::snprintf(sql, sizeof sql, "UPDATE t SET v = v + %lld WHERE id = %d", (long long)(i * 7), i);
        must(db.query(sql));
    }
    must(db.query("COMMIT"));
    must(db.query("DELETE FROM t WHERE id >= 56"));
    std::vector<std::vector<std::string>> rows;
    must(db.query("SELECT id, k, v FROM t ORDER BY id", &rows));
    uint64_t h = 0xcbf29ce484222325ULL;
    int n = 0;
    for (auto& r : rows) {
        if (r.size() < 3) continue;
        h = fnv_add(h, r[0] + "|" + r[1] + "|" + r[2]);
        n++;
    }
    std::vector<std::vector<std::string>> sum_rows, cnt_rows;
    must(db.query("SELECT CAST(SUM(v) AS CHAR) FROM t", &sum_rows));
    must(db.query("SELECT COUNT(*) FROM t WHERE k LIKE 'k0%'", &cnt_rows));
    std::string sum = sum_rows.empty() || sum_rows[0].empty() ? "0" : sum_rows[0][0];
    std::string cnt = cnt_rows.empty() || cnt_rows[0].empty() ? "0" : cnt_rows[0][0];
    h = fnv_add(h, sum);
    std::printf("SQL rows=%d sum=%s k0=%s hash=%016llx\n", n, sum.c_str(), cnt.c_str(), (unsigned long long)h);
    db.close_conn();
    return 0;
}

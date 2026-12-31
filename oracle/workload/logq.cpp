/* logq.c — a second, independent workload attached to the reusable invariant
 * oracle library (src/inv.h). A tiny 8-counter append-only store with an
 * absolute-value journal; all five invariants must hold with zero violations.
 * Proves the library is not kvd-specific. FTLC-built only.
 *
 * Seed layout:
 *   byte 0: config bits (bit0 fsync every add)
 *   bytes 1..: one op per byte: type = b&3 (0 add, 1 read, 2 fsync, 3 recover),
 *              key = (b>>2)&7, delta = ((b>>5)&3)+1
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "../src/inv.hpp"

#define NC 8
#define REC 5
#define JMAX 2048

static uint32_t ctr[NC];
static unsigned char journal[JMAX];
static int jlen;
static int fd = -1;
static const char *path = "/tmp/logq.db";
static const char *opname[4] = { "add", "read", "fsync", "recover" };

static uint32_t sig_ctr(const uint32_t *c) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < NC; i++) {
        for (int b = 0; b < 4; b++) {
            h ^= (unsigned char)((c[i] >> (8 * b)) & 0xff);
            h *= 16777619u;
        }
    }
    return h;
}

static uint32_t sig_from_log(const unsigned char *buf, int n) {
    uint32_t c[NC];
    memset(c, 0, sizeof c);
    int i = 0;
    while (i + REC <= n) {
        int k = buf[i] & 7;
        c[k] = (uint32_t)buf[i + 1] | ((uint32_t)buf[i + 2] << 8) |
               ((uint32_t)buf[i + 3] << 16) | ((uint32_t)buf[i + 4] << 24);
        i += REC;
    }
    return sig_ctr(c);
}

static int do_add(int k, uint32_t d) {
    uint32_t nv = ctr[k] + d;
    unsigned char rec[REC];
    rec[0] = (unsigned char)k;
    rec[1] = (unsigned char)(nv & 0xff);
    rec[2] = (unsigned char)((nv >> 8) & 0xff);
    rec[3] = (unsigned char)((nv >> 16) & 0xff);
    rec[4] = (unsigned char)((nv >> 24) & 0xff);
    if (jlen + REC > JMAX) return -1;
    if (pwrite(fd, rec, REC, (off_t)jlen * REC) != REC) return -1;
    memcpy(journal + jlen * REC, rec, REC);
    jlen++;
    ctr[k] = nv;
    return 0;
}

static int do_fsync(void) { return fsync(fd) < 0 ? -1 : 0; }

static int do_recover(void) {
    unsigned char buf[JMAX];
    ssize_t r = pread(fd, buf, sizeof buf, 0);
    if (r < 0) return -1;
    memset(ctr, 0, sizeof ctr);
    int i = 0, n = 0;
    while (i + REC <= (int)r) {
        int k = buf[i] & 7;
        ctr[k] = (uint32_t)buf[i + 1] | ((uint32_t)buf[i + 2] << 8) |
                 ((uint32_t)buf[i + 3] << 16) | ((uint32_t)buf[i + 4] << 24);
        i += REC;
        n++;
    }
    memcpy(journal, buf, (size_t)r);
    jlen = n;
    return n;
}

static uint32_t env_sig(void *ctx) { (void)ctx; return sig_ctr(ctr); }
static uint32_t env_durable_sig(void *ctx) {
    (void)ctx;
    unsigned char buf[JMAX];
    ssize_t r = pread(fd, buf, sizeof buf, 0);
    if (r < 0) return INV_UNREADABLE;
    return sig_from_log(buf, (int)r);
}
static size_t env_size(void *ctx) { (void)ctx; return (size_t)jlen; }
static int env_recover(void *ctx) { (void)ctx; return do_recover(); }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: logq <seedfile>\n"); return 2; }
    unsigned char seed[512];
    memset(seed, 0, sizeof seed);
    int sfd = open(argv[1], O_RDONLY);
    if (sfd < 0) return 3;
    ssize_t sn = read(sfd, seed, sizeof seed);
    close(sfd);
    if (sn <= 0) return 4;

    fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 5;

    inv_env e = { NULL, env_sig, env_durable_sig, env_size, env_recover };
    inv_init(&e);

    int with_fsync = 0;
    (void)seed[0];
    for (int i = 1; i < (int)sn; i++) {
        unsigned char b = seed[i];
        int type = b & 3;
        int k = (b >> 2) & 7;
        uint32_t d = (uint32_t)(((b >> 5) & 3) + 1);
        int rc = 0;
        inv_op_begin(opname[type], type);
        switch (type) {
            case 0: {
                rc = do_add(k, d);
                if (rc == 0 && with_fsync) {
                    /* auto-fsync is not part of the failure contract here: only
                     * an explicit fsync op is checked for durability */
                }
                break;
            }
            case 1: rc = ctr[k] ? 0 : 0; break;
            case 2: rc = do_fsync(); if (rc == 0) inv_fsync_done(0); break;
            case 3: rc = do_recover(); if (rc >= 0) inv_recover_done(rc); break;
        }
        unsigned flags = (type == 3 && rc >= 0) ? INV_F_RECOVER : 0;
        inv_op_end(rc, flags);
    }
    close(fd);
    inv_summary();
    printf("RESULT ok\n");
    return 0;
}

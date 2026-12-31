/* kvd2i.c — kvd2 (key/value store with journal, snapshot, recovery) wired to the
 * reusable invariant oracle library (src/inv.h). FTLC-built only.
 *
 * All five invariants from inv.h are checked: atomicity, durability,
 * recovery_consistency, monotonicity, idempotence. The library prints
 * INVARIANT <kind> ... on each violation and one INVSTAT line at exit.
 *
 * Mutants (compile with -DKVD_MUT=N):
 *   0  original kvd2 (known bugs: do_put updates tbl before journal write;
 *      do_recover clears tbl before its read can fail)
 *   1  durability bug        — do_put never writes the journal record to disk
 *   2  recovery consistency  — do_recover drops the last journal record
 *   3  monotonicity bug      — a failed journal write resets jlen to 0
 *   4  idempotence bug       — the second recover call mutates the table
 *
 * Seed file layout:
 *   byte 0: config bits (bit0 fsync every put, bit1 verify every op)
 *   bytes 1..: one op per byte, type = b&7, key = (b>>3)&15, arg = (b>>7)&1
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/inv.hpp"

#define KEYS 16
#define JMAX 2048
#define NCOV 96

#ifndef KVD_MUT
#define KVD_MUT 0
#endif

typedef struct { uint32_t val; int used; } slot;

static slot tbl[KEYS];
static unsigned char journal[JMAX];
static int jlen = 0;
static int snap_ok = 0;
static uint32_t snap_hash = 0;
static unsigned long long hash = 0xcbf29ce484222325ULL;
static unsigned char covhits[NCOV];
static int did_compact;

static const char *opname[8] = { "put", "get", "del", "fsync", "compact", "scan", "verify", "recover" };

#define COV(id) do { if ((id) < NCOV) covhits[(id)]++; } while (0)

static void mix(uint64_t x) { hash ^= x; hash *= 0x100000001b3ULL; }

static int fd = -1;
static const char *path = NULL;

static uint32_t state_sig(void) {
    uint32_t h = 2166136261u;
    for (int k = 0; k < KEYS; k++) {
        unsigned char b = (unsigned char)(tbl[k].used ? 1 : 0);
        h ^= b; h *= 16777619u;
        for (int i = 0; i < 4; i++) {
            h ^= (unsigned char)((tbl[k].val >> (8 * i)) & 0xff);
            h *= 16777619u;
        }
    }
    return h;
}

static uint32_t sig_from_journal(const unsigned char *buf, int n) {
    slot tmp[KEYS];
    memset(tmp, 0, sizeof tmp);
    int i = 0;
    while (i < n) {
        if (buf[i] == 'C') { i++; continue; }
        if (buf[i] & 0x80) {
            int k = buf[i] & 0x0f;
            tmp[k].used = 0; tmp[k].val = 0;
            i += 1;
            continue;
        }
        if (i + 6 > n) break;
        int k = buf[i] & 0x0f;
        uint32_t v = (uint32_t)buf[i + 1] | ((uint32_t)buf[i + 2] << 8) |
                     ((uint32_t)buf[i + 3] << 16) | ((uint32_t)buf[i + 4] << 24);
        tmp[k].used = 1; tmp[k].val = v;
        i += 6;
    }
    uint32_t h = 2166136261u;
    for (int k = 0; k < KEYS; k++) {
        unsigned char b = (unsigned char)(tmp[k].used ? 1 : 0);
        h ^= b; h *= 16777619u;
        for (int j = 0; j < 4; j++) {
            h ^= (unsigned char)((tmp[k].val >> (8 * j)) & 0xff);
            h *= 16777619u;
        }
    }
    return h;
}

static int dwrite(const void *buf, size_t n, off_t off) {
    ssize_t w = pwrite(fd, buf, n, off);
    if (w != (ssize_t)n) return -1;
    return 0;
}

static int dread(void *buf, size_t n, off_t off) {
    ssize_t r = pread(fd, buf, n, off);
    if (r != (ssize_t)n) return -1;
    return 0;
}

static uint32_t journal_hash(const unsigned char *buf, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= buf[i]; h *= 16777619u; }
    return h;
}

static int do_put(int k, int arg, int with_fsync) {
    COV(1);
    uint32_t v = (uint32_t)((k * 2654435761u) ^ (arg ? 0xa5a5a5a5u : 0x5a5a5a5au) ^ (uint32_t)jlen);
    if (!tbl[k].used) { COV(2); tbl[k].used = 1; }
    else if (tbl[k].val == v) { COV(3); return 0; }
    else { COV(4); }
    tbl[k].val = v;
    if (jlen + 6 > JMAX) {
        COV(5);
        if (dwrite("C", 1, jlen) < 0) { COV(6); return -1; }
        COV(7);
        jlen = 0;
        did_compact = 1;
        if (do_put(k, arg, with_fsync) < 0) { COV(8); return -1; }
        COV(9);
        return 0;
    }
    unsigned char rec[6];
    rec[0] = (unsigned char)k;
    rec[1] = (unsigned char)(v & 0xff);
    rec[2] = (unsigned char)((v >> 8) & 0xff);
    rec[3] = (unsigned char)((v >> 16) & 0xff);
    rec[4] = (unsigned char)((v >> 24) & 0xff);
    rec[5] = (unsigned char)((v >> 8) ^ (v & 0xff) ^ k);
#if KVD_MUT == 1
    /* durability mutant: record lives only in memory, never on disk */
    (void)rec;
#else
    if (dwrite(rec, 6, 256 + jlen) < 0) {
        COV(10);
#if KVD_MUT == 3
        /* monotonicity mutant: a failed journal write shrinks the journal */
        jlen = 0;
#endif
        return -1;
    }
#endif
    memcpy(journal + jlen, rec, 6);
    jlen += 6;
    COV(11);
    if (with_fsync) {
        if (fsync(fd) < 0) { COV(12); return -1; }
        COV(13);
        inv_fsync_done(0);
    }
    return 0;
}

static int do_get(int k) {
    COV(20);
    if (!tbl[k].used) { COV(21); return 0; }
    COV(22);
    mix(tbl[k].val);
    return 1;
}

static int do_del(int k) {
    COV(30);
    if (!tbl[k].used) { COV(31); return 0; }
    tbl[k].used = 0;
    tbl[k].val = 0;
    COV(32);
    if (jlen + 1 > JMAX) { COV(33); return -1; }
    unsigned char rec = (unsigned char)(0x80 | k);
    if (dwrite(&rec, 1, 256 + jlen) < 0) { COV(34); return -1; }
    journal[jlen++] = rec;
    COV(35);
    return 0;
}

static int do_compact(void) {
    COV(40);
    const char *tmp = "/tmp/kvd2i.snap.tmp";
    int sfd = open(tmp, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (sfd < 0) { COV(41); return -1; }
    unsigned char buf[KEYS * 5];
    int n = 0, count = 0;
    for (int k = 0; k < KEYS; k++) {
        if (tbl[k].used) {
            buf[n++] = (unsigned char)k;
            buf[n++] = (unsigned char)(tbl[k].val & 0xff);
            buf[n++] = (unsigned char)((tbl[k].val >> 8) & 0xff);
            buf[n++] = (unsigned char)((tbl[k].val >> 16) & 0xff);
            buf[n++] = (unsigned char)((tbl[k].val >> 24) & 0xff);
            count++;
        }
    }
    if (count == 0) COV(42);
    else if (count > 8) COV(43);
    else COV(44);
    if (pwrite(sfd, buf, (size_t)n, 0) != n) { close(sfd); COV(45); return -1; }
    if (fsync(sfd) < 0) { close(sfd); COV(46); return -1; }
    close(sfd);
    if (rename(tmp, path) < 0) { COV(47); return -1; }
    snap_ok = 1;
    snap_hash = 0;
    for (int i = 0; i < n; i++) snap_hash = snap_hash * 31u + buf[i];
    mix(0x48); mix(snap_hash);
    COV(48);
    return 0;
}

static int do_scan(int arg) {
    COV(50);
    int found = 0;
    for (int k = 0; k < KEYS; k++)
        if (tbl[k].used && ((k & 1) == arg)) found++;
    if (found == 0) COV(51);
    else if (found == 1) COV(52);
    else if (found > 8) COV(53);
    else COV(54);
    mix((uint64_t)found);
    return found;
}

static int do_verify(void) {
    COV(60);
    unsigned char buf[JMAX];
    int n = jlen;
    if (dread(buf, (size_t)n, 256) < 0) { COV(61); return -1; }
    if (memcmp(buf, journal, (size_t)n) != 0) { COV(62); return -1; }
    COV(63);
    mix(journal_hash(buf, n));
    return 0;
}

static int do_recover(void) {
    COV(70);
#if KVD_MUT == 4
    static int rec_calls;
    rec_calls++;
#endif
    memset(tbl, 0, sizeof tbl);
    unsigned char buf[JMAX];
    ssize_t r = pread(fd, buf, sizeof buf, 256);
    if (r < 0) { COV(71); return -1; }
    if (r == 0) { COV(72); return 0; }
    COV(73);
    int i = 0, good = 0;
#if KVD_MUT == 2
    int last_k = -1;
    slot last_prev;
    memset(&last_prev, 0, sizeof last_prev);
#endif
    while (i < (int)r) {
        if (buf[i] == 'C') { COV(74); i++; continue; }
        if (buf[i] & 0x80) {
            if (i + 1 > (int)r) { COV(75); break; }
            int k = buf[i] & 0x0f;
#if KVD_MUT == 2
            last_k = k; last_prev = tbl[k];
#endif
            tbl[k].used = 0; tbl[k].val = 0;
            COV(76); i += 1; good++;
            continue;
        }
        if (i + 6 > (int)r) { COV(77); break; }
        unsigned char *rec = buf + i;
        int k = rec[0] & 0x0f;
        uint32_t v = (uint32_t)rec[1] | ((uint32_t)rec[2] << 8) | ((uint32_t)rec[3] << 16) |
                     ((uint32_t)rec[4] << 24);
#if KVD_MUT == 2
        last_k = k; last_prev = tbl[k];
#endif
        tbl[k].used = 1; tbl[k].val = v;
        good++; i += 6;
    }
#if KVD_MUT == 2
    /* recovery consistency mutant: forget the last journal record */
    if (last_k >= 0) tbl[last_k] = last_prev;
#endif
    jlen = 0;
#if KVD_MUT == 4
    /* idempotence mutant: a second recovery in the same process mutates state */
    if (rec_calls > 1 && good > 0) {
        tbl[0].used = 1;
        tbl[0].val ^= 0x9e3779b9u;
    }
#endif
    mix(0x79); mix((uint64_t)good);
    COV(78);
    return good;
}

static uint32_t env_sig(void *ctx) { (void)ctx; return state_sig(); }

static uint32_t env_durable_sig(void *ctx) {
    (void)ctx;
    unsigned char buf[JMAX];
    ssize_t r = pread(fd, buf, sizeof buf, 256);
    if (r < 0) return INV_UNREADABLE;
    return sig_from_journal(buf, (int)r);
}

static size_t env_size(void *ctx) { (void)ctx; return (size_t)jlen; }
static int env_recover(void *ctx) { (void)ctx; return do_recover(); }

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: kvd2i <opseedfile>\n"); return 2; }
    unsigned char seed[512];
    memset(seed, 0, sizeof seed);
    int sfd = open(argv[1], O_RDONLY);
    if (sfd < 0) { COV(90); printf("seed_err\n"); return 3; }
    ssize_t sn = read(sfd, seed, sizeof seed);
    close(sfd);
    if (sn <= 0) { COV(91); printf("empty_seed\n"); return 4; }

    path = "/tmp/kvd2i.db";
    fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { COV(92); printf("open_err\n"); return 5; }
    COV(93);

    inv_env e = { NULL, env_sig, env_durable_sig, env_size, env_recover };
    inv_init(&e);

    int with_fsync = seed[0] & 1;
    int with_verify = (seed[0] >> 1) & 1;
    int nops = (int)sn - 1;
    int violations = 0;

    for (int i = 0; i < nops; i++) {
        unsigned char b = seed[1 + i];
        if (b == 0xff) { COV(94); break; }
        int type = b & 7;
        int k = (b >> 3) & 15;
        int arg = (b >> 7) & 1;
        int rc = 0;
        did_compact = 0;
        inv_op_begin(opname[type], type);
        switch (type) {
            case 0: rc = do_put(k, arg, with_fsync); break;
            case 1: rc = do_get(k); break;
            case 2: rc = do_del(k); break;
            case 3:
                COV(80);
                if (fsync(fd) < 0) { COV(81); rc = -1; } else { COV(82); inv_fsync_done(0); }
                break;
            case 4: rc = do_compact(); break;
            case 5: rc = do_scan(arg); break;
            case 6: rc = do_verify(); break;
            case 7: rc = do_recover(); break;
        }
        if (rc < 0) {
            COV(83);
            if (with_verify) {
                if (do_verify() < 0) COV(84); else COV(85);
            }
        } else {
            COV(87);
        }
        if (type == 7 && rc >= 0) inv_recover_done(rc);
        unsigned flags = 0;
        if (rc >= 0 && (type == 4 || did_compact)) flags |= INV_F_COMPACT;
        if (rc >= 0 && type == 7) flags |= INV_F_RECOVER;
        inv_op_end(rc, flags);
    }

    if (with_verify) {
        if (do_verify() < 0) COV(88); else COV(89);
    }
    if (snap_ok) { mix(0xb3); mix(snap_hash); } else { mix(0xb4); }
    int used = 0;
    for (int k = 0; k < KEYS; k++) used += tbl[k].used;
    close(fd);
    unlink("/tmp/kvd2i.snap.tmp");

    inv_summary();
    printf("RESULT hash=%016llx used=%d violations=%d\n", hash, used, violations);
    printf("COV ");
    int first = 1;
    for (int i = 0; i < NCOV; i++) {
        if (covhits[i]) {
            printf("%s%d:%d", first ? "" : ",", i, (int)covhits[i]);
            first = 0;
        }
    }
    printf("\n");
    return 0;
}

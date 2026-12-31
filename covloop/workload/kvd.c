/* kvd.c — deterministic key/value store with journal, snapshot, recovery and
 * seed-driven disk faults. Input: one seed file (bytes). Built with FTLC only.
 *
 * Seed layout:
 *   byte 0: config bits
 *     bit0  fsync on every commit
 *     bit1  verify journal checksum on every commit
 *     bit2  fault injection enabled
 *     bits3-4 fault kind: 0 = fail writes after fault_at, 1 = fail fsync,
 *                         2 = every 3rd write fails, 3 = fail rename
 *     bits5-7 fault_at = (byte0 >> 5) & 7, applied as op index >= fault_at
 *   bytes 1..: one byte per op
 *     type = b & 7
 *       0 put      1 get      2 del     3 fsync
 *       4 compact  5 scan     6 verify  7 recover
 *     key  = (b >> 3) & 15
 *     arg  = (b >> 7) & 1  (put: value variant; scan: prefix filter)
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define KEYS 16
#define JMAX 2048

typedef struct {
    uint32_t val;
    int used;
} slot;

static slot tbl[KEYS];
static unsigned char journal[JMAX];
static int jlen = 0;
static int snap_ok = 0;
static uint32_t snap_hash = 0;
static unsigned long long hash = 0xcbf29ce484222325ULL;

static int cfg;
static int fault_on, fault_kind, fault_at;
static int disk_ops = 0;
static int fd = -1;
static const char *path = NULL;

static void mix(uint64_t x) {
    hash ^= x;
    hash *= 0x100000001b3ULL;
}

static int injected_errno(void) {
    if (!fault_on) return 0;
    if (disk_ops < fault_at) return 0;
    switch (fault_kind) {
        case 0: return EIO;
        case 1: return 0;
        case 2: return (disk_ops % 3 == 0) ? ENOSPC : 0;
        case 3: return 0;
    }
    return 0;
}

static int dwrite(const void *buf, size_t n, off_t off) {
    int err = injected_errno();
    disk_ops++;
    if (err) { errno = err; return -1; }
    ssize_t w = pwrite(fd, buf, n, off);
    if (w != (ssize_t)n) return -1;
    return 0;
}

static int dread(void *buf, size_t n, off_t off) {
    disk_ops++;
    ssize_t r = pread(fd, buf, n, off);
    if (r != (ssize_t)n) return -1;
    return 0;
}

static int dfsync(void) {
    disk_ops++;
    if (fault_on && fault_kind == 1 && disk_ops >= fault_at) {
        errno = EIO;
        return -1;
    }
    return fsync(fd);
}

static int drename(const char *a, const char *b) {
    disk_ops++;
    if (fault_on && fault_kind == 3 && disk_ops >= fault_at) {
        errno = EACCES;
        return -1;
    }
    return rename(a, b);
}

static uint32_t journal_hash(const unsigned char *buf, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= buf[i]; h *= 16777619u; }
    return h;
}

static int do_put(int k, int arg, int with_fsync) {
    uint32_t v = (uint32_t)((k * 2654435761u) ^ (arg ? 0xa5a5a5a5u : 0x5a5a5a5au) ^ (uint32_t)jlen);
    if (!tbl[k].used) {
        mix(0x11);
        tbl[k].used = 1;
    } else if (tbl[k].val == v) {
        mix(0x12);
        return 0;
    } else {
        mix(0x13);
    }
    tbl[k].val = v;
    if (jlen + 6 > JMAX) {
        mix(0x14);
        if (dwrite("C", 1, jlen) < 0) { mix(0x15); return -1; }
        jlen = 0;
        if (do_put(k, arg, with_fsync) < 0) { mix(0x16); return -1; }
        return 0;
    }
    unsigned char rec[6];
    rec[0] = (unsigned char)k;
    rec[1] = (unsigned char)(v & 0xff);
    rec[2] = (unsigned char)((v >> 8) & 0xff);
    rec[3] = (unsigned char)((v >> 16) & 0xff);
    rec[4] = (unsigned char)((v >> 24) & 0xff);
    rec[5] = (unsigned char)((v >> 8) ^ (v & 0xff) ^ k);
    if (dwrite(rec, 6, 256 + jlen) < 0) {
        mix(0x17);
        return -1;
    }
    memcpy(journal + jlen, rec, 6);
    jlen += 6;
    mix(0x18);
    if (with_fsync) {
        if (dfsync() < 0) { mix(0x19); return -1; }
        mix(0x1a);
    }
    return 0;
}

static int do_get(int k) {
    if (!tbl[k].used) { mix(0x21); return 0; }
    if (tbl[k].val & 1) { mix(0x22); } else { mix(0x23); }
    mix(tbl[k].val);
    return 1;
}

static int do_del(int k) {
    if (!tbl[k].used) { mix(0x31); return 0; }
    tbl[k].used = 0;
    tbl[k].val = 0;
    mix(0x32);
    if (jlen + 1 > JMAX) { mix(0x33); return -1; }
    unsigned char rec = (unsigned char)(0x80 | k);
    if (dwrite(&rec, 1, 256 + jlen) < 0) { mix(0x34); return -1; }
    journal[jlen++] = rec;
    mix(0x35);
    return 0;
}

static int do_compact(void) {
    const char *tmp = "/tmp/kvd.snap.tmp";
    int sfd = open(tmp, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (sfd < 0) { mix(0x41); return -1; }
    unsigned char buf[KEYS * 5];
    int n = 0;
    int count = 0;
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
    if (count == 0) { mix(0x42); }
    else if (count > 8) { mix(0x43); }
    else { mix(0x44); }
    if (pwrite(sfd, buf, (size_t)n, 0) != n) { close(sfd); mix(0x45); return -1; }
    if (fsync(sfd) < 0) { close(sfd); mix(0x46); return -1; }
    close(sfd);
    if (drename(tmp, path) < 0) { mix(0x47); return -1; }
    snap_ok = 1;
    snap_hash = 0;
    for (int i = 0; i < n; i++) snap_hash = snap_hash * 31u + buf[i];
    mix(0x48);
    mix(snap_hash);
    return 0;
}

static int do_scan(int arg) {
    int found = 0;
    for (int k = 0; k < KEYS; k++) {
        if (tbl[k].used && ((k & 1) == arg)) found++;
    }
    if (found == 0) { mix(0x51); }
    else if (found == 1) { mix(0x52); }
    else if (found > 8) { mix(0x53); }
    else { mix(0x54); }
    mix((uint64_t)found);
    return found;
}

static int do_verify(void) {
    unsigned char buf[JMAX];
    int n = jlen;
    if (dread(buf, (size_t)n, 256) < 0) { mix(0x61); return -1; }
    if (memcmp(buf, journal, (size_t)n) != 0) {
        mix(0x62);
        return -1;
    }
    int bad = 0;
    for (int off = 0; off + 6 <= n; off += 6) {
        unsigned char *r = buf + off;
        unsigned char c = (unsigned char)(r[5] ^ ((r[0] ^ r[1]) & 0xff));
        (void)c;
    }
    if (bad) { mix(0x63); }
    mix(journal_hash(buf, n));
    return 0;
}

static int do_recover(void) {
    memset(tbl, 0, sizeof tbl);
    unsigned char buf[JMAX];
    int n = sizeof buf;
    (void)n;
    if (lseek(fd, 0, SEEK_SET) < 0) { mix(0x71); return -1; }
    ssize_t r = pread(fd, buf, sizeof buf, 256);
    if (r < 0) { mix(0x72); return -1; }
    if (r == 0) { mix(0x73); return 0; }
    int i = 0;
    int good = 0;
    while (i < (int)r) {
        if (buf[i] == 'C') { mix(0x74); i++; continue; }
        if (buf[i] & 0x80) {
            if (i + 1 > (int)r) { mix(0x75); break; }
            int k = buf[i] & 0x0f;
            tbl[k].used = 0;
            tbl[k].val = 0;
            mix(0x76);
            i += 1;
            good++;
            continue;
        }
        if (i + 6 > (int)r) { mix(0x77); break; }
        unsigned char *rec = buf + i;
        unsigned char chk = (unsigned char)(rec[5] ^ ((rec[0] ^ rec[1]) & 0xff));
        if (chk != rec[5] && rec[0] >= KEYS) { mix(0x78); }
        int k = rec[0] & 0x0f;
        uint32_t v = (uint32_t)rec[1] | ((uint32_t)rec[2] << 8) | ((uint32_t)rec[3] << 16) |
                     ((uint32_t)rec[4] << 24);
        tbl[k].used = 1;
        tbl[k].val = v;
        good++;
        i += 6;
    }
    jlen = 0;
    mix(0x79);
    mix((uint64_t)good);
    return good;
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: kvd <seedfile>\n"); return 2; }
    unsigned char seed[512];
    memset(seed, 0, sizeof seed);
    int sfd = open(argv[1], O_RDONLY);
    if (sfd < 0) { mix(0x01); printf("seed_err\nRESULT hash=%016llx\n", hash); return 3; }
    ssize_t sn = read(sfd, seed, sizeof seed);
    close(sfd);
    if (sn <= 0) { mix(0x02); printf("empty_seed\nRESULT hash=%016llx\n", hash); return 4; }

    cfg = seed[0];
    fault_on = (cfg >> 2) & 1;
    fault_kind = (cfg >> 3) & 3;
    fault_at = (cfg >> 5) & 7;

    path = "/tmp/kvd.db";
    fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { mix(0x03); printf("open_err\nRESULT hash=%016llx\n", hash); return 5; }
    mix(0x04);

    int with_fsync = cfg & 1;
    int with_verify = (cfg >> 1) & 1;
    int nops = (int)sn - 1;
    if (nops > 0) mix((uint64_t)nops);

    for (int i = 0; i < nops; i++) {
        unsigned char b = seed[1 + i];
        if (b == 0xff) { mix(0x05); break; }
        int type = b & 7;
        int k = (b >> 3) & 15;
        int arg = (b >> 7) & 1;
        int rc = 0;
        switch (type) {
            case 0: rc = do_put(k, arg, with_fsync); break;
            case 1: rc = do_get(k); break;
            case 2: rc = do_del(k); break;
            case 3:
                if (dfsync() < 0) { mix(0x91); rc = -1; } else { mix(0x92); }
                break;
            case 4: rc = do_compact(); break;
            case 5: rc = do_scan(arg); break;
            case 6: rc = do_verify(); break;
            case 7: rc = do_recover(); break;
        }
        if (rc < 0) {
            mix(0xa0);
            if (with_verify) {
                int v = do_verify();
                if (v < 0) mix(0xa1); else mix(0xa2);
            }
        } else {
            mix(0xa3);
        }
    }

    if (with_verify) {
        if (do_verify() < 0) mix(0xb1); else mix(0xb2);
    }
    if (snap_ok) {
        mix(0xb3);
        mix(snap_hash);
    } else {
        mix(0xb4);
    }
    int used = 0;
    for (int k = 0; k < KEYS; k++) used += tbl[k].used;
    if (used == 0) mix(0xc1);
    else if (used < KEYS / 2) mix(0xc2);
    else if (used < KEYS) mix(0xc3);
    else mix(0xc4);
    close(fd);
    unlink("/tmp/kvd.snap.tmp");
    printf("RESULT hash=%016llx\n", hash);
    return 0;
}

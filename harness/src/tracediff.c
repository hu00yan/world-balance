/* tracediff — compare two detsim traces and report the first divergence.
 * Exit 0: traces identical. Exit 1: diverged. Exit 2: usage/IO error.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char **lines;
    size_t n, cap;
    unsigned long long hash;
    unsigned long long events;
    int exit_code;
} trace_t;

static int load(const char *path, trace_t *t) {
    memset(t, 0, sizeof(*t));
    t->exit_code = -999;
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "tracediff: cannot open %s\n", path); return -1; }
    char buf[1024];
    while (fgets(buf, sizeof buf, f)) {
        size_t l = strlen(buf);
        while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
        if (buf[0] == '#') {
            char *h = strstr(buf, "hash=");
            if (h) sscanf(h, "hash=%llx", &t->hash);
            char *e = strstr(buf, "events=");
            if (e) sscanf(e, "events=%llu", &t->events);
            char *x = strstr(buf, "exit=");
            if (x) sscanf(x, "exit=%d", &t->exit_code);
            continue;
        }
        if (!buf[0]) continue;
        if (t->n == t->cap) {
            t->cap = t->cap ? t->cap * 2 : 256;
            t->lines = (char **)realloc(t->lines, t->cap * sizeof(char *));
        }
        t->lines[t->n++] = strdup(buf);
    }
    fclose(f);
    return 0;
}

/* compare fields seq|pid|name|detail|ret; ignore pid when ignore_pid */
static int lines_equal(const char *a, const char *b, int ignore_pid) {
    if (!ignore_pid) return !strcmp(a, b);
    const char *pa1 = strchr(a, '|'); if (!pa1) return !strcmp(a, b);
    const char *pb1 = strchr(b, '|'); if (!pb1) return 0;
    const char *pa2 = strchr(pa1 + 1, '|'); const char *pb2 = strchr(pb1 + 1, '|');
    if (!pa2 || !pb2) return 0;
    size_t la = (size_t)(pa1 - a), lb = (size_t)(pb1 - b);
    if (la != lb || memcmp(a, b, la) != 0) return 0;           /* seq */
    return !strcmp(pa2, pb2);                                  /* everything after pid */
}

int main(int argc, char **argv) {
    int ignore_pid = 0, summary = 0, first_only = 0;
    const char *paths[2] = {NULL, NULL};
    int pi = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ignore-pid")) ignore_pid = 1;
        else if (!strcmp(argv[i], "--summary")) summary = 1;
        else if (!strcmp(argv[i], "--first")) first_only = 1;
        else if (argv[i][0] == '-' && argv[i][1]) { fprintf(stderr, "usage: tracediff [--ignore-pid] [--summary] [--first] a.trace b.trace\n"); return 2; }
        else if (pi < 2) paths[pi++] = argv[i];
    }
    if (pi != 2) { fprintf(stderr, "usage: tracediff [--ignore-pid] [--summary] [--first] a.trace b.trace\n"); return 2; }
    trace_t A, B;
    if (load(paths[0], &A) != 0) return 2;
    if (load(paths[1], &B) != 0) return 2;

    size_t i = 0, j = 0, divs = 0;
    while (i < A.n || j < B.n) {
        if (i >= A.n || j >= B.n) {
            if (divs == 0) {
                printf("DIVERGE event %zu: %s has %s\n", i + 1,
                       i >= A.n ? "A" : "B", i >= A.n ? "no more events" : "");
                if (i < A.n) printf("  B: (end)\n  A: %s\n", A.lines[i]);
                if (j < B.n) printf("  A: (end)\n  B: %s\n", B.lines[j]);
            }
            divs++;
            if (first_only) break;
            if (i < A.n) i++;
            else j++;
            continue;
        }
        if (!lines_equal(A.lines[i], B.lines[j], ignore_pid)) {
            divs++;
            if (divs == 1) {
                printf("DIVERGE event index %zu (A seq %zu, B seq %zu)\n", i + 1, i + 1, j + 1);
                printf("  A: %s\n  B: %s\n", A.lines[i], B.lines[j]);
            }
            if (first_only) break;
        }
        i++; j++;
    }
    if (divs == 0 && A.n != B.n) divs = 1;
    if (divs == 0 && (A.hash != B.hash || A.events != B.events)) {
        printf("DIVERGE hash: A=%016llx (%llu) B=%016llx (%llu)\n", A.hash, A.events, B.hash, B.events);
        divs++;
    }
    if (divs == 0) {
        if (!summary) printf("MATCH events=%zu hash=%016llx exit_A=%d exit_B=%d\n", A.n, A.hash, A.exit_code, B.exit_code);
        return 0;
    }
    printf("MISMATCH divergent_events=%zu events_A=%zu events_B=%zu hash_A=%016llx hash_B=%016llx\n",
           divs, A.n, B.n, A.hash, B.hash);
    return 1;
}

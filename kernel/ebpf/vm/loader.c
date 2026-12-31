#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <stdint.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/random.h>
#include <sys/time.h>
#include <sys/auxv.h>
#include <bpf/libbpf.h>
#include <bpf/bpf.h>

static inline uint64_t rdtsc(void){ uint32_t a,d; __asm__ volatile("lfence; rdtsc" : "=a"(a), "=d"(d)); return ((uint64_t)d<<32)|a; }
static int quiet_fn(enum libbpf_print_level lvl, const char *fmt, va_list ap){ if (lvl==LIBBPF_DEBUG) return 0; return vfprintf(stderr, fmt, ap); }

static struct bpf_link *try_attach(const char *path, struct bpf_object **obj_out, int *err_out) {
    *err_out = 0;
    struct bpf_object *obj = bpf_object__open_file(path, NULL);
    if (!obj) { *err_out = errno; return NULL; }
    int r = bpf_object__load(obj);
    if (r) { *err_out = -r; bpf_object__close(obj); return NULL; }
    struct bpf_program *prog;
    bpf_object__for_each_program(prog, obj) {
        struct bpf_link *link = bpf_program__attach(prog);
        if (!link) { *err_out = errno; bpf_object__close(obj); return NULL; }
        *obj_out = obj; return link;
    }
    bpf_object__close(obj); return NULL;
}
static void detach(struct bpf_link *link, struct bpf_object *obj) { if (link) bpf_link__destroy(link); if (obj) bpf_object__close(obj); }

static double bench_cgt(int n) {
    struct timespec ts; uint64_t t0 = rdtsc();
    for (int i = 0; i < n; i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    return (double)(rdtsc()-t0)/n;
}
static double bench_vdso(int n) {
    struct timespec ts; uint64_t t0 = rdtsc();
    for (int i = 0; i < n; i++) clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)(rdtsc()-t0)/n;
}

static double uptime_s(void){ FILE *f=fopen("/proc/uptime","r"); double u=0; if(f){ if(fscanf(f,"%lf",&u)!=1) u=0; fclose(f);} return u; }
static void rate_test(const char *label) {
    int n=1000000; struct timespec ts;
    double u0=uptime_s();
    for (int i=0;i<n;i++) syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts);
    double u1=uptime_s();
    double dt=u1-u0;
    printf("rate %s: %d calls in %.3f s -> %.0f calls/s (%.1f ns/call)\n", label, n, dt, dt>0?n/dt:0, dt>0?dt*1e9/n:0);
}

int main(void) {
    libbpf_set_print(quiet_fn);
    printf("=== loader start uid=%d ===\n", getuid());
    printf("AT_SYSINFO_EHDR=%#lx\n", (unsigned long)getauxval(AT_SYSINFO_EHDR));
    { FILE *f=fopen("/proc/self/maps","r"); char line[256]; while(f&&fgets(line,sizeof line,f)) if(strstr(line,"vdso")) printf("map: %s", line); if(f)fclose(f); }
    struct bpf_object *obj = NULL; struct bpf_link *link; int err; int n = 200000;

    double base[3], att[3], vbase[3], vatt[3];
    for (int i = 0; i < 3; i++) { base[i] = bench_cgt(n); vbase[i] = bench_vdso(n); }

    link = try_attach("/cgt.bpf.o", &obj, &err);
    if (link) {
        struct timespec tv1 = {777,888}; clock_gettime(CLOCK_MONOTONIC, &tv1);
        printf("vDSO clock_gettime while fmod_ret active (should be real, not sentinel): %ld.%09ld\n", tv1.tv_sec, tv1.tv_nsec);
        struct timespec ts2 = {777, 888}; errno = 0;
        long rr = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts2);
        printf("cgt fmod_ret: ret=%ld errno=%d(%s) ts=%ld.%09ld\n", rr, errno, strerror(errno), ts2.tv_sec, ts2.tv_nsec);
        for (int i = 0; i < 3; i++) { att[i] = bench_cgt(n); vatt[i] = bench_vdso(n); }
        detach(link, obj); obj = NULL;
        struct timespec ts4; errno = 0; rr = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &ts4);
        printf("after detach: ret=%ld errno=%d ts=%ld.%09ld\n", rr, errno, ts4.tv_sec, ts4.tv_nsec);
    } else printf("cgt fmod_ret FAILED errno=%d\n", err);
    printf("cycles/op raw cgt baseline: %.1f %.1f %.1f | attached: %.1f %.1f %.1f (%+.1f = %+.1f%%)\n",
        base[0],base[1],base[2], att[0],att[1],att[2],
        (att[0]+att[1]+att[2]-base[0]-base[1]-base[2])/3.0,
        100.0*((att[0]+att[1]+att[2])/(base[0]+base[1]+base[2])-1.0));
    printf("cycles/op vDSO baseline: %.1f %.1f %.1f | with fmod_ret active: %.1f %.1f %.1f\n",
        vbase[0],vbase[1],vbase[2], vatt[0],vatt[1],vatt[2]);
    /* pass-through fmod_ret (returns 0 -> original runs): true overhead of trampoline+prog */
    { double p0[4], p1[4];
      for (int i=0;i<4;i++) p0[i]=bench_cgt(n);
      link = try_attach("/cgt0.bpf.o", &obj, &err);
      if (link) {
        for (int i=0;i<4;i++) p1[i]=bench_cgt(n);
        struct timespec tsz = {777,888}; long r = syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &tsz);
        printf("cgt0 pass-through: ret=%ld ts=%ld.%09ld\n", r, tsz.tv_sec, tsz.tv_nsec);
        rate_test("with pass-through fmod_ret");
        detach(link, obj); obj = NULL;
        rate_test("baseline (after detach)");
        printf("cycles/op raw cgt baseline: %.1f %.1f %.1f %.1f | pass-through fmod_ret: %.1f %.1f %.1f %.1f | delta %+.1f cyc (%+.2f%%)\n",
          p0[0],p0[1],p0[2],p0[3], p1[0],p1[1],p1[2],p1[3],
          ((p1[0]+p1[1]+p1[2]+p1[3])-(p0[0]+p0[1]+p0[2]+p0[3]))/4.0,
          100.0*(((p1[0]+p1[1]+p1[2]+p1[3])/(p0[0]+p0[1]+p0[2]+p0[3]))-1.0));
      } else printf("cgt0 FAILED errno=%d\n", err);
    }

    struct timespec tsv = {777, 888}; clock_gettime(CLOCK_MONOTONIC, &tsv);
    printf("vDSO sample (no attach now): %ld.%09ld\n", tsv.tv_sec, tsv.tv_nsec);

    link = try_attach("/gr.bpf.o", &obj, &err);
    if (link) {
        unsigned char b[16] = {0}; errno = 0;
        long r = syscall(SYS_getrandom, b, 16, 0);
        printf("gr fmod_ret(ret=0): ret=%ld errno=%d data=%02x%02x\n", r, errno, b[0], b[1]);
        detach(link, obj); obj = NULL;
    } else printf("gr FAILED errno=%d\n", err);

    link = try_attach("/gtod.bpf.o", &obj, &err);
    if (link) {
        struct timeval tv = {777, 888}; errno = 0;
        long r = syscall(SYS_gettimeofday, &tv, NULL);
        printf("gtod raw syscall fmod_ret(ret=-77): ret=%ld errno=%d(%s) tv=%ld.%06ld\n", r, errno, strerror(errno), (long)tv.tv_sec, (long)tv.tv_usec);
        struct timeval tv2 = {555, 666}; errno = 0;
        int rr2 = gettimeofday(&tv2, NULL);
        printf("gtod glibc/vDSO while fmod_ret active: ret=%d errno=%d tv=%ld.%06ld\n", rr2, errno, (long)tv2.tv_sec, (long)tv2.tv_usec);
        time_t tt = time(NULL);
        printf("glibc time() while fmod_ret active: %ld\n", (long)tt);
        detach(link, obj); obj = NULL;
    } else printf("gtod FAILED errno=%d\n", err);

    link = try_attach("/tsec.bpf.o", &obj, &err);
    if (link) {
        errno = 0; long r = syscall(SYS_time, NULL);
        printf("time fmod_ret(ret=-55): ret=%ld errno=%d(%s)\n", r, errno, strerror(errno));
        detach(link, obj); obj = NULL;
    } else printf("tsec FAILED errno=%d\n", err);

    printf("=== loader done ===\n");
    return 0;
}

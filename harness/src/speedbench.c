/* speedbench — same fixed workload, native vs simulated (ptrace+virtclock).
 * usage: speedbench [--ops N] [--seed S] [--target PATH] [--work DIR] [--json]
 * Wall times are parent CLOCK_MONOTONIC around the child run.
 */
#include "detsim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static int run_native(char *const argv[], int *exit_code) {
    pid_t p = fork();
    if (p == 0) {
        int devnull = open("/dev/null", 1);
        if (devnull >= 0) { dup2(devnull, 1); close(devnull); }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st = 0;
    waitpid(p, &st, 0);
    if (WIFEXITED(st)) *exit_code = WEXITSTATUS(st);
    else *exit_code = 128 + WTERMSIG(st);
    return 0;
}

int main(int argc, char **argv) {
    long ops = 5000;
    unsigned long long seed = 1;
    const char *target = "./bin/target";
    const char *workdir = "/tmp";
    const char *fasttrace = "./bin/fasttrace";
    int json = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--ops") && i + 1 < argc) ops = atol(argv[++i]);
        else if (!strcmp(argv[i], "--seed") && i + 1 < argc) seed = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--target") && i + 1 < argc) target = argv[++i];
        else if (!strcmp(argv[i], "--work") && i + 1 < argc) workdir = argv[++i];
        else if (!strcmp(argv[i], "--fasttrace") && i + 1 < argc) fasttrace = argv[++i];
        else if (!strcmp(argv[i], "--json")) json = 1;
        else { fprintf(stderr, "usage: speedbench [--ops N] [--seed S] [--target PATH] [--work DIR] [--json]\n"); return 2; }
    }
    char opsbuf[32], filebuf[512], tracebuf[512];
    snprintf(opsbuf, sizeof opsbuf, "%ld", ops);
    snprintf(filebuf, sizeof filebuf, "%s/speedbench.data", workdir);
    snprintf(tracebuf, sizeof tracebuf, "%s/speedbench.trace", workdir);

    char *nargv[] = {(char *)target, (char *)"bench", (char *)filebuf, opsbuf, NULL};

    int ec_native = 0, ec_sim = 0;
    double t0 = now_ms();
    run_native(nargv, &ec_native);
    double native_ms = now_ms() - t0;

    ds_cfg cfg;
    ds_cfg_init(&cfg);
    cfg.seed = seed;
    cfg.trace_path = tracebuf;
    ds_result res;
    t0 = now_ms();
    if (ds_trace_run(nargv, &cfg, &res) != 0) { perror("speedbench sim"); return 1; }
    double sim_ms = now_ms() - t0;
    double native_ops_s = ops / (native_ms / 1000.0);
    double sim_ops_s = ops / (sim_ms / 1000.0);
    double ev_per_op = (double)res.events / (double)ops;

    int ec_fast = -1;
    double fast_ms = 0.0;
    if (access(fasttrace, X_OK) == 0) {
        char *fargv[] = {(char *)fasttrace, (char *)"--trace", tracebuf, (char *)"--seed", (char *)"1",
                         (char *)"--quiet", (char *)"--", (char *)target, (char *)"bench",
                         filebuf, opsbuf, NULL};
        t0 = now_ms();
        run_native(fargv, &ec_fast);
        fast_ms = now_ms() - t0;
    }
    unlink(tracebuf);
    unlink(filebuf);
    double fast_ops_s = fast_ms > 0 ? ops / (fast_ms / 1000.0) : 0.0;

    if (json) {
        printf("{\"ops\":%ld,\"native_ms\":%.3f,\"sim_ms\":%.3f,\"native_ops_s\":%.1f,"
               "\"sim_ops_s\":%.1f,\"slowdown\":%.2f,\"sim_events\":%llu,\"events_per_op\":%.2f,"
               "\"tracer_us_per_event\":%.2f,\"exit_native\":%d,\"exit_sim\":%d,"
               "\"fast_ms\":%.3f,\"fast_ops_s\":%.1f,\"fast_vs_ptrace\":%.2f,\"exit_fast\":%d}\n",
               ops, native_ms, sim_ms, native_ops_s, sim_ops_s,
               sim_ms / (native_ms > 0 ? native_ms : 1e-9), res.events, ev_per_op,
               (sim_ms * 1000.0) / (double)(res.events ? res.events : 1), ec_native, res.exit_code,
               fast_ms, fast_ops_s, fast_ms > 0 ? sim_ms / fast_ms : 0.0, ec_fast);
    } else {
        printf("speedbench ops=%ld (target=%s)\n", ops, target);
        printf("  native    : %9.2f ms   %10.1f ops/s   (%.2f us/op)\n", native_ms, native_ops_s, native_ms * 1000.0 / ops);
        printf("  simulated : %9.2f ms   %10.1f ops/s   (%.2f us/op)\n", sim_ms, sim_ops_s, sim_ms * 1000.0 / ops);
        printf("  slowdown  : %.2fx   events=%llu (%.2f/op)  tracer cost=%.2f us/event\n",
               sim_ms / (native_ms > 0 ? native_ms : 1e-9), res.events, ev_per_op,
               (sim_ms * 1000.0) / (double)(res.events ? res.events : 1));
        if (ec_fast >= 0)
            printf("  fast(seccomp): %9.2f ms   %10.1f ops/s   (%.2f us/op)  %.1fx faster than ptrace, %.2fx slower than native\n",
                   fast_ms, fast_ops_s, fast_ms * 1000.0 / ops,
                   fast_ms > 0 ? sim_ms / fast_ms : 0.0,
                   fast_ms > 0 ? fast_ms / native_ms : 0.0);
        printf("  exit codes: native=%d simulated=%d fast=%d\n", ec_native, res.exit_code, ec_fast);
    }
    return (ec_native == 0 && res.exit_code == 0) ? 0 : 1;
}

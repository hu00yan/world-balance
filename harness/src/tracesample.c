/* tracesample — run an unmodified binary under ptrace and record its decisions.
 *
 * usage:
 *   tracesample --trace out.trace [--seedfile plan.seed | fault flags] -- cmd args...
 *
 * seed file (detsim-seed v1, one event per line):
 *   # detsim-seed v1 seed=1
 *   clock.jump at=7 ms=5000
 *   disk.errno at=10 errno=EIO ops=15 count=1
 *   net.loss   at=1  pct=25
 *   net.delay  at=1  ms=5
 *   sched.pick actor=2 at=3        (serial scheduler, implies --follow)
 *   effect.<x> at=4 value=<v>      (lane-A effect table entries; ignored here)
 *
 * legacy flags (equivalent to building the matching plan events):
 *   --seed N              deterministic seed for virtual clock / RNG / faults (default 1)
 *   --no-virtclock        record real syscall values (still records every syscall)
 *   --net-loss PCT        deterministic packet loss on send/recv (percent)
 *   --net-delay MS        wall delay added to each send/recv
 *   --clock-jump MS[@SEQ] jump the virtual clock once at/after event SEQ
 *   --disk-errno NAME[@SEQ[,OPS]]  inject errno (EIO, ENOSPC, ...) on disk ops
 *                                  OPS: 1=write 2=fsync 4=open 8=read (default 15)
 *   --fault-at SEQ        gate all legacy faults to start at event SEQ (default 1)
 *   --sched               serial scheduler without an explicit sched.pick event
 *   --follow              trace fork/clone/vfork children too
 *   --max-events N        stop after N syscall entries
 *   --quiet               do not print the summary line
 */
#include "detsim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void usage(void) {
    fprintf(stderr,
        "usage: tracesample --trace FILE [--seedfile PLAN | fault flags] [--seed N]\n"
        "                   [--no-virtclock] [--net-loss PCT] [--net-delay MS]\n"
        "                   [--clock-jump MS[@SEQ]] [--disk-errno NAME[@SEQ[,OPS]]]\n"
        "                   [--fault-at SEQ] [--sched] [--follow] [--max-events N] [--quiet]\n"
        "                   -- cmd args...\n");
}

int main(int argc, char **argv) {
    ds_cfg cfg;
    ds_cfg_init(&cfg);
    ds_plan_ev plan[DS_MAX_PLAN];
    int plan_n = 0;
    memset(plan, 0, sizeof plan);
    const char *seedfile = NULL;
    int quiet = 0, seed_given = 0, want_sched = 0;
    long fault_at = 1;
    /* legacy flags, converted to plan events after the loop */
    int l_disk_errno = 0, l_disk_ops = 15, l_net_loss = 0, l_net_delay = 0;
    long l_disk_at = 0, l_clock_ms = 0, l_clock_at = 0;

    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--")) { i++; break; }
        if (!strcmp(a, "--trace") && i + 1 < argc) cfg.trace_path = argv[++i];
        else if (!strcmp(a, "--seedfile") && i + 1 < argc) seedfile = argv[++i];
        else if (!strcmp(a, "--seed") && i + 1 < argc) { cfg.seed = strtoull(argv[++i], NULL, 0); seed_given = 1; }
        else if (!strcmp(a, "--no-virtclock")) cfg.virtclock = 0;
        else if (!strcmp(a, "--net-loss") && i + 1 < argc) l_net_loss = atoi(argv[++i]);
        else if (!strcmp(a, "--net-delay") && i + 1 < argc) l_net_delay = atoi(argv[++i]);
        else if (!strcmp(a, "--clock-jump") && i + 1 < argc) {
            char *spec = argv[++i];
            char *at = strchr(spec, '@');
            if (at) { *at = 0; l_clock_at = atol(at + 1); }
            l_clock_ms = atol(spec);
        } else if (!strcmp(a, "--disk-errno") && i + 1 < argc) {
            char *spec = argv[++i];
            char *at = strchr(spec, '@');
            char *ops = NULL;
            if (at) { *at = 0; ops = strchr(at + 1, ','); if (ops) { *ops = 0; ops++; } l_disk_at = atol(at + 1); }
            l_disk_errno = (int)ds_str_to_errno(spec);
            if (ops) l_disk_ops = atoi(ops);
        } else if (!strcmp(a, "--fault-at") && i + 1 < argc) fault_at = atol(argv[++i]);
        else if (!strcmp(a, "--sched")) want_sched = 1;
        else if (!strcmp(a, "--follow")) cfg.follow = 1;
        else if (!strcmp(a, "--max-events") && i + 1 < argc) cfg.max_events = atol(argv[++i]);
        else if (!strcmp(a, "--quiet")) quiet = 1;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else { usage(); return 2; }
    }
    if (i >= argc) { usage(); return 2; }
    if (!cfg.trace_path) cfg.trace_path = "/dev/stdout";

    if (seedfile) {
        unsigned long long pseed = 0, phash = 0;
        if (ds_plan_load_file(seedfile, plan, DS_MAX_PLAN, &plan_n, &pseed, &phash) != 0) {
            fprintf(stderr, "tracesample: cannot read seed file %s\n", seedfile);
            return 2;
        }
        if (!seed_given && pseed) cfg.seed = pseed;
    }
    /* legacy flags -> plan events at fault_at (same semantics as before) */
    if (l_clock_ms && plan_n < DS_MAX_PLAN) {
        ds_plan_ev *e = &plan[plan_n++];
        memset(e, 0, sizeof *e);
        e->kind = DS_PEV_CLOCK_JUMP; e->op[0] = 0;
        e->at = l_clock_at ? l_clock_at : fault_at; e->ms = l_clock_ms;
    }
    if (l_disk_errno && plan_n < DS_MAX_PLAN) {
        ds_plan_ev *e = &plan[plan_n++];
        memset(e, 0, sizeof *e);
        e->kind = DS_PEV_DISK_ERRNO;
        e->at = l_disk_at ? l_disk_at : fault_at; e->err = l_disk_errno; e->ops = l_disk_ops; e->count = 0;
    }
    if (l_net_loss && plan_n < DS_MAX_PLAN) {
        ds_plan_ev *e = &plan[plan_n++];
        memset(e, 0, sizeof *e);
        e->kind = DS_PEV_NET_LOSS; e->at = fault_at; e->pct = l_net_loss;
    }
    if (l_net_delay && plan_n < DS_MAX_PLAN) {
        ds_plan_ev *e = &plan[plan_n++];
        memset(e, 0, sizeof *e);
        e->kind = DS_PEV_NET_DELAY; e->at = fault_at; e->ms = l_net_delay;
    }
    cfg.plan = plan;
    cfg.plan_n = plan_n;
    cfg.plan_hash = ds_plan_hash(plan, plan_n, cfg.seed);
    if (want_sched || ds_plan_has_kind(plan, plan_n, DS_PEV_SCHED_PICK)) {
        cfg.serial = 1;
        cfg.follow = 1;
    }

    ds_result res;
    if (ds_trace_run(&argv[i], &cfg, &res) != 0) { perror("detsim run"); return 1; }
    if (!quiet) {
        printf("HASH %016llx events=%llu exit=%d\n", res.hash, res.events, res.exit_code);
    }
    return res.exit_code;
}

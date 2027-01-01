# Real application pilot — Envoy 1.40.2 (HTTP proxy)

Run 2027-01-01 on `egress-b` (ptrace lane) and `egress-a` (kernel lane, KVM),
x86_64. Envoy is the official static release binary
(`envoy-1.40.2-linux-x86_64`, 106,860,504 bytes, sha256
`1d64506e25c1844f146162ddb2ece7010fa4e784faddb40a079021491f1f03cc` per the
GitHub release page). `envoy --version` prints
`b2d89e0ae53916f28770771fbdd49c5c99c5c5a2/1.40.2/Clean/RELEASE/BoringSSL`.

**Result: the userspace ptrace lane cannot reproduce Envoy's trace (threads +
epoll event loop), while the kernel lane (`bzImage.rng2`, `ds.wl=`) gives a
same-seed MATCH on two independent boots.** Both the proxy result hash and the
proxy's own 242 stable stat counters matched.

## Deployment (real config, real traffic)

Static bootstrap `envoy.yaml` (in `docs/apps/scripts/envoy.yaml`):

- admin `127.0.0.1:29001`
- listener `127.0.0.1:29000` → `http_connection_manager` → router → cluster `upstream`
- cluster `upstream`: `STATIC`, endpoint `127.0.0.1:28080`, `connect_timeout: 0.5s`

Workload: two FTLC-built helpers (`docs/apps/scripts/envoy-upstream.cpp`,
`envoy-client.cpp`):

- `upstream` — an HTTP/1.1 server answering `hello-<n>` and closing.
- `client N 29001` — N sequential `GET /` requests through Envoy, FNV-1a over the
  bodies, then `GET /stats` from the admin port and a second FNV-1a over the
  stable (`http.ingress_http.*`, `cluster.upstream.*`, `listener.*`) stat lines,
  then `POST /quitquitquit`.

Native (no world-balance), `egress-b`:

```sh
cd ~/wbapps-p1/envoy && ./run.sh
CLIENT ok=8/8 hash=63987023bed3b19b
```

## Route 1 — userspace ptrace lane (`wb run`, egress-b)

`wb` is the v1.0.0 tree built with FTLC (`make wb harness FTLC=~/ftlc-x64-linux`).

### Plain `wb run` (root process only)

Upstream + client driven from the shell (`drive.sh`), Envoy traced as the root
command so the tracer's vDSO patch lands on the Envoy image:

```sh
./wb run --seed 7 --repeat 2 --trace-dir ~/wbapps-p1/envoy/d1 -- \
  ~/wbapps-p1/envoy/envoy -c ~/wbapps-p1/envoy/envoy.yaml -l error --base-id 0
```

```text
rep1   exit=0   events=1583 hash=b60c603b9ed727a4
rep2   exit=0   events=1578 hash=4cf4326bdc5e2be3
DIVERGE event index 442 (A seq 442, B seq 442)
  A: 442|gettid|a0=0 a1=0 a2=0 a3=0|1
  B: 442|mmap|a0=20ddc0000000 len=1073741824 prot=0 flags=1048610|...
MISMATCH divergent_events=917 events_A=1583 events_B=1578
RESULT: DIVERGED
```

### `--sched` (deterministic serial scheduler + follow)

```sh
./wb run --seed 7 --repeat 2 --sched --trace-dir ~/wbapps-p1/envoy/s1 -- \
  ~/wbapps-p1/envoy/envoy -c ~/wbapps-p1/envoy/envoy.yaml -l error --base-id 0
```

The run never finishes. `rep1.trace` stops at event 1692 in an event-loop
thread: `6|epoll_wait|epfd=15 maxevents=32 timeout=92|1` followed by one
`clock_gettime`, and the trace stops growing (killed after 60–110 s).
With the shell driver under `--sched` the scheduler reports
`# seed-event sched.deadlock at=175` (exit 137) after the script's first
`$(dirname …)` command substitution, and the rest of the script then runs
untraced after the tracer exits.

### Fault-injected run (ptrace lane)

```sh
./wb seed new --seed 7 --disk-errno EIO@1,count=1 --out ~/wbapps-p1/envoy/fault_eio.seed
# seed=7 ; disk.errno at=1 count=1 errno=5 ops=15 ; plan hash 2f24815e8623337a
~/wbapps-p1/envoy/drive_fault.sh ~/wbapps-p1/envoy/feio ~/wbapps-p1/envoy/fault_eio.seed
```

```text
rep1   exit=0   events=1585 hash=6be35f95800d8997
CLIENT ok=8/8 hash=63987023bed3b19b
5|openat|dirfd=4294967196 path=/etc/ld.so.cache flags=524288 FAULT=disk_errno|-5
```

One `FAULT=disk_errno` hits the loader cache open and Envoy tolerates it (the
proxy still serves 8/8). The same seedfile repeated twice still diverges on the
thread interleaving above.

## Route 2 — kernel lane (egress-a, `bzImage.rng2`, `ds.wl=`)

Guest initrd = the A4 initrd tree (`~/detsimA4/initrd`: busybox, python3,
`scxrun.cpp`, `detsched.bpf.o`, `detsim_eff`, the A4 `init`) plus `envoy`,
`upstream`, `client`, `envoy.yaml` and the driver `/workload_envoy` (a shell
script that creates `/dev/shm`, brings up `lo`, starts upstream + envoy, waits
for the listener in `/proc/net/tcp` (`:7148` = 29000), prints `date +%s` and
runs the client), and the glibc libraries (`libc`, `libm`, `librt`, `libdl`,
`libpthread`, `libresolv`, `libgcc_s`).

```sh
#!/bin/sh   # /workload_envoy  (the driver; comm prefix "workload")
cd /
mkdir -p /dev/shm /tmp
mount -t tmpfs tmpfs /dev/shm 2>/dev/null
chmod 1777 /dev/shm /tmp
ifconfig lo 127.0.0.1 up 2>/dev/null || ip link set lo up 2>/dev/null
/upstream &
./envoy -c /envoy.yaml -l error --base-id 0 &
i=0; while ! grep -q ':7148' /proc/net/tcp; do i=$((i+1)); [ $i -gt 5000 ] && break; done
echo "GUEST_DATE=$(date +%s)"
./client 8 29001
```

```sh
cd ~/wbapps-p1/envoy
qemu-system-x86_64 -m 2048 -smp 1 -kernel ~/detsimA4/bzImage.rng2 \
  -initrd initrd_envoy.cpio.gz \
  -append "console=ttyS0 rdinit=/init panic=-1 ds.seed=7 ds.mask=13 ds.scx=1 ds.wl=workload_envoy detsim_rng.seed=7" \
  -nographic -no-reboot -enable-kvm -cpu host
```

Measured (two boots each):

| arm | cmdline | result |
|---|---|---|
| seed 7, run 1 | `ds.seed=7 ds.mask=13 ds.scx=1 ds.wl=workload_envoy detsim_rng.seed=7` | `GUEST_DATE=1700007000` · `CLIENT ok=8/8 hash=63987023bed3b19b` · `ENVOY_STATS lines=242 hash=7d356afa62fc5ed7` · `EFF_DONE status=0` |
| seed 7, run 2 | same | identical (all four values) |
| seed 8 | `ds.seed=8 … detsim_rng.seed=8` | `GUEST_DATE=1700008000` (seed visible), stats hash same |
| fault `ds.fault=clockjump.seed` (`clock.jump at=1 ms=5000`) | seed 7 | `GUEST_DATE=1700007005` (+5 s, fault fired), stats hash `7d356afa62fc5ed7`, `EFF_DONE status=0` (2/2 identical) |

`GUEST_DATE` is the guest's `date +%s` — virtual `1700000000 + seed*1000 + n`,
so the seed and the injected 5 s jump are observable in the workload output.
The app runs 12+ threads inside the guest; single-vCPU sched_ext FIFO + the
patched clock give the same Envoy stat counters on every boot.

## Simulator gaps found (concrete)

1. **ptrace lane does not follow Envoy's threads by default.** Envoy creates 12
   worker threads (`clone3`); only the main thread is traced, and the untraced
   threads interleave the main thread's syscalls (`gettid` vs `mmap` at event
   442, 917 differing events).
2. **`--sched` has no event-loop/readiness model.** The cooperative scheduler
   only recognises futex wait values (`futex_would_block`); a thread blocked in
   `epoll_wait` is declared parked and the trace stops (event 1692, never
   resumes). There is no virtual timeout advance for `epoll_wait`, `poll`,
   `select` or `timerfd`, so any event-driven server deadlocks.
3. **`--sched` treats blocking syscalls as 50 ms parks** (250×200 µs WNOHANG
   spin). With a shell driver the scheduler logs `sched.deadlock at=175`,
   SIGKILLs the root and the rest of the script runs untraced — so a
   `bash -c`/script wrapper silently produces a truncated trace instead of
   failing.
4. **Kernel-lane fault engine is scoped to comm prefix `workload`.** All
   injected events (clock.jump/disk.errno/net.loss/proc.*) apply only to the
   driver process (`workload_envoy`); Envoy, upstream and client are separate
   comms so no fault ever reaches the proxy's sockets or files. Faults were
   therefore limited to global effects (`clock.jump`).
5. **Kernel-lane result is not a trace hash.** The lane has no per-run trace
   hash; the comparison is on workload-printed hashes. Envoy's timestamps in
   its log are virtual (2023-11-14 22:13:20 + seed), so seed sensitivity is
   only visible via what the workload prints (`GUEST_DATE`, `ENVOY_STATS`).
6. **Guest needs `/dev/shm` (tmpfs) and `lo` up** before Envoy starts
   (`cannot open shared memory region /envoy_shared_memory_0` otherwise, and the
   client cannot reach `127.0.0.1` with `lo` down). The A4 initrd does neither.
7. **Envoy's upstream test suite is out of reach here.** Envoy's tests are
   Bazel-built C++ (`test/…`, ~50k+ test cases) and require the Clang toolchain
   + bazel; this crew builds only with FTLC (no gcc/clang), and a from-source
   Envoy build needs >15 GB and 1 h+. Nothing was run from it — the smallest
   gap is a prebuilt Envoy test corpus or a decision to allow Clang for
   third-party Envoy builds. What was verified instead is the real proxy
   workload above plus `envoy --mode validate -c envoy.yaml` inside the guest.

## Files

- `docs/apps/scripts/envoy.yaml`, `envoy-upstream.cpp`, `envoy-client.cpp`, `envoy-run.sh`

## Round 2 re-test on ptrace lane (main `105f9bc`, 2027-01-01, egress-b)

`wb` rebuilt with FTLC 0.5.11 from `105f9bc`; same Envoy binary, YAML and helpers.

### Plain `wb run` (threads followed by default now)

`~/wbapps-p1/envoy/drive_r2.sh ~/wbapps-p1/envoy/r2-plain` issues 8 GETs + admin stats
per rep:

```text
rep1   exit=0   events=2784  hash=4e33f214d26698a0
rep2   exit=0   events=2754  hash=e76f6a755c012dca
DIVERGE event index 442
  A: 442|1|gettid|args=none|1
  B: 442|1|mmap|a0=ptr len=1073741824 prot=0 flags=1048610|4294967296
MISMATCH divergent_events=1876
CLIENT ok=8/8 hash=63987023bed3b19b   (rep1)
CLIENT ok=8/8 hash=8f7bb32265207dc1   (rep2, admin stats include rep1 state)
```

Threads are now traced (2784 vs 1583 events; `gettid` shows `args=none`), but the
real OS scheduling interleaving between Envoy's 12 threads still reorders the trace
(917→1876 differing events). Gap 1 is closed on coverage, not on ordering.

### `--sched`

No longer stalls at event 1692 and no `sched.deadlock`: the run advances (the parked
epoll tracee is polled now). It is just very slow: 180 s produced 14,912 events
(rep1.trace, virtual clock 1700000010.65 = 10.65 virtual seconds) and did not reach
the end of the first serving rep. The shell driver timeout killed it, so there is
still no serving hash from `--sched`. Gap 2 (no virtual timeout/readiness model for
epoll/poll/timerfd, 50 ms parks per blocking syscall) is softened to a throughput
limit rather than an immediate deadlock.

Gaps 3-7 unchanged. Kernel-lane results above were not re-run in round 2.

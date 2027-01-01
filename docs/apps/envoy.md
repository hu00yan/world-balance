# Real application pilot — Envoy 1.40.2 (HTTP proxy)

Run 2027-01-01 on `egress-b` (ptrace lane) and `egress-a` (kernel lane, KVM),
x86_64. Envoy is the official static release binary
(`envoy-1.40.2-linux-x86_64`, 106,860,504 bytes, sha256
`1d64506e25c1844f146162ddb2ece7010fa4e784faddb40a079021491f1f03cc` per the
GitHub release page). `envoy --version` prints
`b2d89e0ae53916f28770771fbdd49c5c99c5c5a2/1.40.2/Clean/RELEASE/BoringSSL`.

**Result: the kernel lane (`bzImage.rng2`, `ds.wl=`) gives a same-seed MATCH on
two independent boots** (both the proxy result hash and the proxy's own 242
stable stat counters matched). The userspace ptrace lane cannot reproduce
Envoy's trace yet: at 105f9bc `--sched` follows all of Envoy's threads and
completes the workload (exit 0), but two same-seed runs still DIVERGE at event
451 (see the `--sched` re-run below).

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

### `--sched` re-run at 105f9bc (threads followed) — 2027-01-01

`wb` rebuilt from main 105f9bc (`make wb harness FTLC=~/ftlc`), whose tracer
waits on the selected tracee only, polls parked tracees by ordinal, and resumes
a new child after its initial stop. `--sched` passes `--follow`, so the 12
worker threads are now traced (13+ tracees: ord 1 main, ord 2..13 the first
thread wave, 14..21 their children).

Driver `drive_sched1.sh` (one `wb run --repeat 1` per arm; upstream from the
shell; a patient client whose connect retry is 60 000×1 ms, one request):

```sh
./wb run --seed 7 --repeat 1 --sched --trace-dir ~/wbapps-p1/envoy/s105a -- \
  ~/wbapps-p1/envoy/envoy -c ~/wbapps-p1/envoy/envoy.yaml -l error --base-id 0
./client_p 1 29001
```

```text
arm A: rep1 exit=0 events=2397 hash=01aead5117cb23d3  CLIENT ok=1/1 hash=9c55a691e9f6fe3c  ENVOY_STATS lines=256 hash=ce8cfc94d3cbdb77
arm B: rep1 exit=0 events=2237 hash=8d76010283ed34f5  CLIENT ok=1/1 hash=9c55a691e9f6fe3c  ENVOY_STATS lines=256 hash=15e71976681feb6b
DIVERGE event index 451 (A seq 451, B seq 451)
  A: 451|1|clock_gettime|clk=0 ts=1700000000.577000000|0
  B: 451|1|gettid|args=none|1
MISMATCH divergent_events=1467 events_A=2397 events_B=2237
```

What changed versus the pre-105f9bc run:

- the trace no longer stops at `epoll_wait` (was event 1692); the run completes
  and Envoy exits 0 (client `ok=1/1`, the same `9c55a691e9f6fe3c` body hash in
  both arms, stats counters served);
- the 12 threads are followed: the trace carries ords 2..21, not just the main
  thread.
- it is still not deterministic. First difference is event 451, in the main
  thread's startup loop: A runs 4 `clock_gettime(CLOCK_REALTIME)` iterations
  (`1700000000.575..578`), B runs 2 and then `gettid`. Later the worker pool is
  created in a different order (ord 19/20/21 are cloned by ords 10/11/12 in A
  and 10/11/12 in B at different points; thread 11 has 192 events in B vs 34 in
  A), and the stats hash differs between the two arms (256 lines both).
- the proxy is very slow under the serial scheduler (~100 s wall per request);
  the stock client's 200×1 ms connect retry failed at request 6, so the run
  uses a longer retry and 1 request per arm.

So 105f9bc fixes the "threads not followed" gap; the remaining ptrace-lane
nondeterminism is in the serial scheduler itself (timer/`clock_gettime` loop
iteration counts and the order threads are admitted), not in thread following.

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

1. **ptrace lane default (plain `wb run`) does not follow Envoy's threads.**
   Envoy creates 12 worker threads (`clone3`); only the main thread is traced,
   and the untraced threads interleave the main thread's syscalls (`gettid` vs
   `mmap` at event 442, 917 differing events). `--sched` passes `--follow` and
   after 105f9bc follows them (see the re-run above); the plain lane still
   traces only the root.
2. **`--sched` has no event-loop/readiness model.** The cooperative scheduler
   only recognises futex wait values (`futex_would_block`); a thread blocked in
   `epoll_wait` is parked and the trace stopped at event 1692 in the pre-105f9bc
   build. After 105f9bc the parked-tracee poll lets the run complete, but the
   scheduler still has no virtual timeout advance for `epoll_wait`, and the
   event-loop/timer loop iteration counts are what diverge first (event 451).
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

- `docs/apps/scripts/envoy.yaml`, `envoy-upstream.cpp`, `envoy-client.cpp`, `envoy-run.sh`,
  `envoy-sched-drive.sh` (one `--sched --repeat 1` arm with the patient client)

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

### `--sched`, one request, patient client (egress-a)

`docs/apps/scripts/envoy-sched-drive.sh` runs one `wb run --seed 7 --repeat 1 --sched`
arm with a patient client (`envoy-client.cpp` with the connect retry raised from
200×1 ms to 60 000×1 ms; one GET + admin `/stats`). The stock client gives up at
request 6: the serial scheduler is slow (~100 s wall per request).

```text
arm A: rep1 exit=0 events=2397 hash=01aead5117cb23d3  CLIENT ok=1/1 hash=9c55a691e9f6fe3c  ENVOY_STATS lines=256 hash=ce8cfc94d3cbdb77
arm B: rep1 exit=0 events=2237 hash=8d76010283ed34f5  CLIENT ok=1/1 hash=9c55a691e9f6fe3c  ENVOY_STATS lines=256 hash=15e71976681feb6b
DIVERGE event index 451 (A seq 451, B seq 451)
  A: 451|1|clock_gettime|clk=0 ts=1700000000.577000000|0
  B: 451|1|gettid|args=none|1
MISMATCH divergent_events=1467 events_A=2397 events_B=2237
```

- all 12+ worker threads are traced (22 distinct tids, ords 1..21);
- both arms serve the request (`CLIENT ok=1/1`, same body hash `9c55a691e9f6fe3c`)
  and exit 0 — `--sched` now completes the workload;
- still not deterministic: the first difference is event 451 in the main thread's
  startup loop (A runs 4 `clock_gettime(CLOCK_REALTIME)` iterations, B runs 2 then
  `gettid`); later the worker pool is created in a different order and the stats
  hash differs (`ce8cfc94d3cbdb77` vs `15e71976681feb6b`).


## Round 4 — re-run check (2027-01-02)

`egress-a`, `--sched --seed 7 --repeat 2` with the stock config:

```sh
./wb run --seed 7 --sched --repeat 2 --trace-dir ~/runs/envoynew -- \
  ~/wbapps-p1/envoy/envoy -c ~/wbapps-p1/envoy/envoy.yaml -l error --base-id 0
```

The ptrace lane does not become a same-seed comparison here: Envoy is the traced root and
the client is an external shell process, so with the virtual clock the 12 worker threads
run their event loops (`epoll_wait timeout=100`) forward without a client to answer —
8,200 events in 90 s, rep1 still in progress when the timeout fired. The earlier named
gaps (vDSO/gettid, `/proc` reads, `--sched` driver deadlock at 175 with a shell driver)
stand. Status unchanged: **ptrace lane DIVERGED / no pin; kernel lane MATCH (unchanged)**.

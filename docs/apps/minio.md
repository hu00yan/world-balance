# MinIO under world-balance

Measured 2027-01-01 on egress-a (Ubuntu 24.04.5, Linux 6.18.0-boxd7 x86_64, 8 vCPU),
MinIO built from source (`github.com/minio/minio` `7aac2a2`, Go 1.24.8), `boto3 1.34.46`.
World-balance `main` `eb35d11`, built with `ftlc 0.5.11`.

## 1. Install

`dl.min.io` no longer serves MinIO binaries — `GET /server/minio/release/linux-amd64/minio`
answers **410 Gone** ("The open-source MinIO Server, MinIO Client (mc) and MinIO KES projects
are archived and no longer maintained"). The pilot builds the server from source instead:

```sh
curl -sSL -o go.tgz https://go.dev/dl/go1.24.8.linux-amd64.tar.gz && tar xzf go.tgz
git clone -q --depth 1 https://github.com/minio/minio ~/minio-src     # go.mod: go 1.24.0
cd ~/minio-src && GOROOT=$HOME/go GOPATH=$HOME/gopath GOTOOLCHAIN=local \
  PATH=$HOME/go/bin:$PATH go build -o ~/wb-apps/bin/minio .
~/wb-apps/bin/minio --version     # minio version DEVELOPMENT.GOGET, go1.24.8
pip3 install --user --break-system-packages boto3
```

## 2. Native workload

Driver: [`apps/minio/minio_driver.py`](../../apps/minio/minio_driver.py). It starts

```
minio server <cwd>/data --address 127.0.0.1:9100 --console-address 127.0.0.1:9101
```

with `MINIO_ROOT_USER=minioadmin`, `MINIO_ROOT_PASSWORD=minioadmin`, `MINIO_BROWSER=off`,
waits on `GET /minio/health/live`, then over the S3 API: `CreateBucket wbucket`,
`PutObject` ×4 (`alpha.txt`, `dir/beta.txt`, `gamma.bin`, `delta.txt`), `GetObject` ×3
compared byte-for-byte, `ListObjectsV2`, and stops the server (process group SIGTERM).

```
$ python3 apps/minio/minio_driver.py 9100
PUT alpha.txt len=10
PUT dir/beta.txt len=9
PUT gamma.bin len=16
PUT delta.txt len=11
GET alpha.txt len=10 match=True
GET dir/beta.txt len=9 match=True
GET gamma.bin len=16 match=True
LIST alpha.txt,delta.txt,dir/beta.txt,gamma.bin
minio_ops=7 exit=0                      # 0.74 s wall
```

## 3. MinIO under wb

```sh
cd ~/wb-rmq
MINIO_BIN=$HOME/wb-apps/bin/minio GOMAXPROCS=1 \
  ./wb run --seed 7 --fresh-cwd -- python3 /home/boxd/wb-apps/minio_driver.py 9100
```

| run | result | hashes / notes |
|---|---|---|
| plain, seed 7, first pair | **DIVERGED** at event 11526 | A `11526\|2\|brk\|a0=0\|115933184` vs B `11526\|1\|read\|fd=5 cnt=50000\|0`; rep1 51,701 ev `28b8531a4223b658` exit 1, rep2 50,240 ev `69bb2baad468630a` exit 1 |
| plain, seed 7, clean rep | **DIVERGED** at event 11526 | A `11527\|1\|close\|fd=6\|0` vs B `11525\|2\|execve\|path=minio\|0`; rep1 67,230 ev `9339c4ab5b5bc3dc` **exit 0** (PUT 4 / GET 3 / LIST, `minio_ops=7`), rep2 48,159 ev `79ef69f967f89c0e` exit 4 |
| `--sched`, seed 7 | **stalled** | Go runtime spin (below), 571,942 events in 5 min with no forward progress |

The workload does run under wb: in the rep that gets a clean start the driver prints the
full PUT/GET/LIST flow and exits 0 (the rep1 of the run above). The same-seed pair does
not match, and the first divergence is always in the **process-start interleave**, before
the S3 traffic:

* rep1 vs rep2 differ on which of the two tracees gets the next event after the client's
  `fork/exec` of the server (`close fd=6` vs `execve minio`, or `brk` vs `read fd=5`
  inside boto3's import). The plain lane follows threads but schedules them by arrival,
  so two actions that are not synchronised by the workload land in different orders.
* Under wb the server needs ~60-90k syscalls to reach `/minio/health/live` = 200
  (~2.5 min wall). A client that polls the health endpoint while the server boots
  advances the virtual clock on every `sleep`, so a *clock-budgeted* poll gives up
  before the port opens; the driver had to become attempt-counted (`attempts=`, not
  `time.time()`), and even then the rep can end with the server still spinning.
* `--sched` does not help: with the serial scheduler the Go runtime stalls in
  `runtime.osyield` — `nanosleep(0, 20000)` + two `clock_gettime` per iteration, every
  `nanosleep` carrying `FAULT=virt_sleep advance_ns=20000` — 571,942 events and no
  progress (also with `GOMAXPROCS=1`). The same 20 µs spin shows up in the plain lane
  whenever the server is idle.

### 3.1 Fault injection (`disk.errno`)

`./wb seed new --seed 7 --disk-errno EIO@1,write,count=1 --out minio_fault.seed` (seed hash
`bfe5c7f6cd1bc979`), then
`./wb run --seedfile minio_fault.seed --fresh-cwd -- python3 minio_driver.py 9100`.

| run | result | hashes / notes |
|---|---|---|
| fault, seed 7 | **DIVERGED** at event 11526 (same start-up interleave) | rep1 exit 3 1,847,107 ev `0a0f25955f6d7b7e`, rep2 exit 3 1,853,140 ev `c8da6f2b2e4f41f5` |

The fault itself is delivered identically in both reps: at seq 68460 the first matching
write of the traced MinIO server takes EIO —

```
68460|6|write|fd=5 cnt=8 data=89cd31291d2aefa4 FAULT=disk_errno|-5
```

— and the server never reaches `/minio/health/live`; the driver times out with
`MINIO_TIMEOUT port=9100` (exit 3) in both reps. The trace still diverges at the same
process-start event (`11525|2|execve|path=minio|0` vs `11527|1|close|fd=6|0`), and the Go
idle spin turns a failing boot into ~1.85M events per rep.

## 4. Upstream test suite (minio/minio Go tests)

`go test` on a slice of the internal packages that do not need a running cluster:

```sh
cd ~/minio-src
GOROOT=$HOME/go GOPATH=$HOME/gopath GOTOOLCHAIN=local PATH=$HOME/go/bin:$PATH \
  go test ./internal/bucket/lifecycle/ ./internal/s3select/sql/ ./internal/crypto/ ./internal/event/
ok  	github.com/minio/minio/internal/bucket/lifecycle	0.011s
ok  	github.com/minio/minio/internal/s3select/sql	0.029s
ok  	github.com/minio/minio/internal/crypto	0.008s
ok  	github.com/minio/minio/internal/event	0.095s
```

4 packages / 0 failures. The repo carries 143 `cmd/*_test.go` files plus ~90 across the
`internal/*` packages; this slice is the part that runs standalone without a MinIO
deployment.

**Under wb**: `go test -c -o /tmp/lifecycle.test ./internal/bucket/lifecycle/` and

```sh
./wb run --seed 7 --fresh-cwd -- /tmp/lifecycle.test
#   rep1 exit=0 events=5124 hash=cc62e00a90f7a91a   PASS
#   rep2 exit=0 events=4819 hash=0e91d215d19b92ac   PASS
#   DIVERGED at event 221: A 222|2|clock_gettime ...  B 221|3|rseq ...
```

The package's tests pass in both reps under wb (`PASS` on stdout), and the trace again
diverges at a Go thread start (`rseq` vs `clock_gettime`), not at a functional step.

## 5. Simulator gaps found

1. **Go runtime `osyield` spin vs the virtual clock** — an idle Go process (MinIO server,
   and the Go test binary) spins `nanosleep(20µs)` + 2×`clock_gettime`; wb treats each
   `nanosleep` as `FAULT=virt_sleep` and advances the virtual clock 20 µs, so the spin
   both fills the trace (hundreds of thousands of events) and races the clock ahead of
   real progress. Under `--sched` it never leaves the loop (571,942 events, no progress).
2. **Process-start interleave** — the same-seed pair diverges at the client/server
   start-up boundary (`close` vs `execve`, `brk` vs `read`) even though the workload
   itself is identical; the boot ordering between the python client and the minio server
   is not pinned by the seed.
3. **`/minio/health/live` is 200 only after ~60-90k traced syscalls** — a poll loop
   counted in virtual time burns its budget before that; server-ready waits under wb need
   attempt counts or a start-up event, not `time.time()`.
4. **Port hygiene** — a previous traced run that is interrupted leaves its `minio server`
   alive on 127.0.0.1:9100; the next run's driver then talks to the stale (untraced)
   server (`BucketAlreadyOwnedByYou`) and the trace does not contain the S3 traffic.

## Round 4 — re-run with the serial readiness-order model (2027-01-02)

`egress-a`, `--sched --seed 7 --fresh-cwd --repeat 2`:

```sh
MINIO_BIN=$HOME/wb-apps/bin/minio ./wb run --seed 7 --sched --fresh-cwd --repeat 2 \
  --trace-dir ~/runs/minionew3 -- python3 /home/boxd/wb-apps/minio_driver.py 9100
```

Still **not deterministic, and not for an ordering reason**: the Go runtime under `--sched`
spins — 50,069 events in ~4 minutes, `epoll_pwait timeout=0` returned 0 in a tight loop
while the virtual clock ran ahead by ~65 hours (`clock_gettime ts=1700236356`). The
readiness-order model does not touch this: `epoll_pwait(0)` is a non-blocking poll by
design, and the spin is the Go runtime's own retry loop reacting to the virtual clock. The
plain (non-`--sched`) lane was also re-run (`--seed 7 --fresh-cwd --repeat 2`) and did not
finish rep1 inside 200 s (35k events, still in the startup interleave).

Named gap: **Go runtime spin under the virtual clock** — the same class as the RabbitMQ
live-lock below, not the readiness class. Status: **not MATCH (no pin)**.

## Round 5 — idle-jump gate for far poll deadlines (2027-01-02)

Root cause of the round-4 spin: the Go netpoller calls `epoll_pwait` with a ~30-minute
timeout (`timeout=1799999`). The serial lane armed that as a **virtual** deadline and,
with nothing else ready, jumped the virtual clock to it immediately — 30 virtual minutes
per loop iteration, hence 65 virtual hours in 4 minutes of wall time.

Gate added in `harness/src/detsim_ptrace.c`: a deadline more than 1 s of virtual time
ahead is no longer expired on the virtual clock at once. The lane waits up to 5 s of wall
time for a real kernel completion first (an event-loop wait on the external world) and
only then advances the clock to the deadline. Deadlines within 1 s keep the old behaviour
(50 ms wall, then the virtual jump), so the etcd/CoreDNS timeouts are untouched in kind.

Effect on MinIO (`--sched --seed 7 --fresh-cwd --repeat 2`, `egress-a`):

| | round 4 | round 5 |
|---|---|---|
| virtual clock after ~6 min wall | +65 hours | +120 s |
| events | 50,069 | 43,833 (rep1, still booting) |
| outcome | spin, no progress | genuine boot progress, no health-live inside 380 s |

So the spin is gone, but MinIO still does not reach a verdict inside a practical budget:
the Go server needs 60–90k traced syscalls to come up and the serial lane runs at ~110
events/s wall. Status: **no pin — boot under `--sched` is simply slow, not stuck.**

**Proposed rule if a longer run is wanted** (recorded rather than built): when every
tracee is asleep or parked on a kernel wait whose deadline is far away, the lane should
jump the virtual clock to the earliest *scheduled* deadline only when the run is provably
idle (no tracee with a pending kernel completion), and treat the jump as an idle-jump
that does not itself generate a wake event unless the deadline is within the window above.
The gate above is the cheap half of that; a full idle-jump model would let the tracer
skip the syscall-heavy boot loop entirely.

## Round 6 — long-event-budget run to readiness (2027-01-02)

Two long runs on `egress-a` with the round-5 tracer (`--sched --seed 7 --fresh-cwd --repeat 2`):

| run | wall | events reached (rep1) | outcome |
|---|---|---|---|
| first (2 h timeout) | 2 h | 272,935 | no `/minio/health/live`; still in Go server boot, virtual clock ~+2,000 s |
| second (10 h budget) | 3 h 20 min | 439,935 | same, stopped making progress at 03:28Z (process ended) |

Both runs were making *real* boot progress (`openat`/`mkdirat`/`epoll_ctl` on the server
thread, driver parked in `wait4`), not spinning — the round-5 gate holds. The workload
never reached readiness inside the budget, so **no pin**.

**Where the wall time goes.** The tracer's own cost is ~43 µs/event
(`harness/tests/sanity.sh` speedbench), i.e. ~19 s for 440k events, yet the run took
3 h 20 min — about 37 events/s. Nearly all the time is the scheduler *idling*: the
no-ready loop polls `waitpid(WNOHANG)` and sleeps `usleep(1000)` between tries, and a far
poll deadline waits up to 5 s of wall time per stall. What would shorten it:

1. **Blocking wait instead of the 1 ms poll loop** — wait on the single candidate pid
   (`waitpid(pid, 0)`) with the deadline handled by `setitimer`/`SIGALRM`, instead of
   `WNOHANG + usleep(1000)`. That alone should take the lane from ~40 ev/s towards the
   ~20k ev/s the tracer itself is capable of.
2. **Bounded, not flat, far-deadline patience** — the 5 s gate wait should shrink to the
   next scheduled wake instead of always 5 s.

## Round 7 — blocking waits: ~11x faster lane (2027-01-02)

See the etcd.md round-7 note for the change (`ds_wait_pid_ms`: blocking `waitpid` with a
`SIGALRM` budget, 2 ms candidate steps, 1 ms fallback). MinIO's Go boot goes from ~37 ev/s
(round 6) to ~420 ev/s: 37,735 events in 90 s, 99,576 in 25 min.

Still not pinned in this pass: at ~420 ev/s the 440k events that round 6 needed are ~20 min,
and the workload needs more than that to reach `/minio/health/live`; a 25-minute run is
being measured, see the numbers at the top of this file's round-6/7 sections.

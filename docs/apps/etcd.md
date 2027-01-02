# etcd under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
etcd **v3.5.21** official release binaries (`etcd-v3.5.21-linux-amd64.tar.gz`, Git SHA
`a17edfd`), single-node store (client `http://127.0.0.1:23790`, peer `:23800`, v3
gRPC-gateway HTTP API). World-balance `main` `aa38077` plus the tracer fixes below,
FTLC 0.5.11 x64-linux.

## 1. Install and workload driver

```sh
mkdir -p ~/wb-etcd/bin && cd ~/wb-etcd
curl -fsSL -o etcd.tgz \
  https://github.com/etcd-io/etcd/releases/download/v3.5.21/etcd-v3.5.21-linux-amd64.tar.gz
tar xzf etcd.tgz
cp etcd-v3.5.21-linux-amd64/etcd etcd-v3.5.21-linux-amd64/etcdctl bin/
bin/etcd --version
# etcd Version: 3.5.21
# Git SHA: a17edfd
```

Driver: [`apps/etcd/etcd_driver.c`](../../apps/etcd/etcd_driver.c). It forks the official
`etcd` (single node: `--name n1 --data-dir ./data --listen-client-urls
http://127.0.0.1:23790 --advertise-client-urls ... --listen-peer-urls
http://127.0.0.1:23800 --initial-advertise-peer-urls ... --initial-cluster
n1=http://127.0.0.1:23800 --log-level error`), waits for the v3 HTTP gateway to answer
(`POST /v3/kv/range`), then runs a real key workload over HTTP:

1. `PUT alpha=one`, `PUT beta=two`, `PUT gamma=three` (`POST /v3/kv/put`),
2. `GET alpha` (`POST /v3/kv/range`, checks `"value":"b25l"`),
3. opens a streaming `POST /v3/watch` on `alpha`, updates it with a second connection
   (`alpha=updated`), reads the watch stream until the update event (`dXBkYXRlZA==`)
   appears, prints `WATCH event=1`,
4. `GET alpha` again, checks the new value,
5. prints `workload done` and exits (the tracer reaps the etcd child).

Build and native smoke:

```sh
~/ftlc-x64-linux -std=gnu++23 -O2 -o etcd_driver apps/etcd/etcd_driver.c
rm -rf /tmp/et_nat && mkdir /tmp/et_nat && cd /tmp/et_nat
~/wb-etcd/apps/etcd_driver ~/wb-etcd/bin/etcd 23791 23801
# READY status=200
# OP 0 alpha=one status=200 ok=1
# OP 1 beta=two status=200 ok=1
# OP 2 gamma=three status=200 ok=1
# OP 3 get alpha status=200 ok=1
# WATCH put status=200
# WATCH event=1 bytes=712
# GET-after-watch status=200 value_updated=1
# workload done
```

## 2. etcd under `wb run --seed 7` — completes, DIVERGED

etcd is a Go binary (the server tree is 6 Go runtime threads at GOMAXPROCS=1). Plain mode
and `--sched` without `GOMAXPROCS=1` diverge immediately on runtime threads. With
`GOMAXPROCS=1` and `--sched` the whole workload completes in both repetitions and every
operation succeeds, but the **trace diverges at event 1450**:

```sh
cd ~/wb-etcd/world-balance
GOMAXPROCS=1 GOGC=off GODEBUG=asyncpreemptoff=1 \
  ./wb run --seed 7 --sched --fresh-cwd --repeat 2 --trace-dir /tmp/etw8 -- \
  ~/wb-etcd/apps/etcd_driver ~/wb-etcd/bin/etcd 23790 23800
# rep1   exit=0   events=16334 hash=24fed0767d9a8e88
# rep2   exit=0   events=15609 hash=ec045e866c74e135
# diff  rep1 vs rep2: DIVERGED
# DIVERGE event index 1450 (A seq 1450, B seq 1450)
#   A: 1446|2|epoll_pwait|epfd=5 maxevents=128 timeout=68|0
#   B: 1446|2|epoll_pwait|epfd=5 maxevents=128 timeout=68|1
# RESULT: DIVERGED
# real 2m12s
```

Both reps print the complete workload output (`READY status=200`, `OP 0..3 ... ok=1`,
`WATCH event=1 bytes=712`, `GET-after-watch ... value_updated=1`, `workload done`).
The first divergence is the Go runtime netpoller: the same `epoll_pwait(timeout=68)`
returns 0 (virtual timeout) in one rep and 1 (one ready event) in the other — the serial
lane has no readiness order model between an epoll timeout and socket I/O.

The race is timing-dependent: a repeated invocation with a seed whose fault never fired
(`/tmp/etwf1`) happened to match on both sides of that point:

```text
rep1/rep2 exit=0 events=15620 hash=7d519ef81b9df03f  diff: MATCH
```

so the honest status is **DIVERGED (epoll_pwait readiness vs virtual timeout at event
1450)**, with a full 15–16k-event run per rep and correct etcd responses in both.

Runtime note: the Go runtime's sysmon/netpoll threads generate most of the ~16k events
(clock_gettime/epoll_pwait) and one run takes ~2m10s at 0.19 s/event, so etcd is the
slowest of the small app pilots under the serial ptrace lane.

## 3. Fault injection — WAL EIO

```sh
./wb seed new --seed 7 --disk-errno EIO@1104,3,count=1 --out /tmp/etcd_fault2.seed
# seed=7 / disk.errno at=1104 count=1 errno=5 ops=3  hash=3cecae4075f05302
./wb run --seedfile /tmp/etcd_fault2.seed --sched --fresh-cwd --repeat 2 \
  --trace-dir /tmp/etwf3 -- ~/wb-etcd/apps/etcd_driver ~/wb-etcd/bin/etcd 23790 23800
```

The target is the WAL record write (`write fd=10` to
`0000000000000000-0000000000000000.wal`, the first persistent write of etcd startup).
On `main` `1eb5d0b` + the tracer fixes:

```text
rep1   exit=3   events=9141 hash=fec8a901138e9a38
rep2   exit=3   events=9141 hash=fec8a901138e9a38
diff  rep1 vs rep2: MATCH events=9141 hash=fec8a901138e9a38 exit_A=3 exit_B=3
RESULT: FAILED — target exit=3 is non-zero (pass --expect-exit 3 to accept)
real 0m12s
```

Fault witness: `# seed-event disk.errno at=1104 errno=5 ops=3 seq=1135` and
`1135|2|write|fd=10 cnt=144 ... FAULT=disk_errno|-5`. etcd logs
`failed to save Raft hard state and entries ... write data/member/wal.tmp/0000000000000000-0000000000000000.wal: input/output error`
and dies; the driver prints `READY status=-1` and exits 3. Identical in both reps —
the fault turns the store's first WAL write into a hard failure.

(Measured on `1eb5d0b`; the earlier `aa38077` tree needed ~2m10s for the same workload
before the serial-lane parking commits.)

A path-scoped variant was tried first and did not fire:
`disk.errno at=1 count=1 errno=5 ops=3 path=0000000000000000-0000000000000000.wal`
(hash `ab49844581b0a650`) produced a full successful workload with no
`# seed-event disk.errno` line — the `path=` filter resolves the fd path from the
per-tracee `openat` map and did not match on this write (the write is issued by a
different Go runtime thread than the `openat`). Position-based `at=` fires reliably.

## 4. Upstream test suite slice (etcd v3.5.21 source)

```sh
cd ~/wb-etcd && git clone --depth 1 -b v3.5.21 https://github.com/etcd-io/etcd.git etcd-src
cd etcd-src/client/v3 && go test ./...
# ok  go.etcd.io/etcd/client/v3                    3.127s
# ok  go.etcd.io/etcd/client/v3/concurrency       0.012s
# ok  go.etcd.io/etcd/client/v3/internal/endpoint 0.003s
# ok  go.etcd.io/etcd/client/v3/namespace         0.006s
# ok  go.etcd.io/etcd/client/v3/ordering          0.005s
# ok  go.etcd.io/etcd/client/v3/yaml              0.007s
cd ../server && go test -count=1 ./storage/... ./mvcc/... ./etcdserver/api/v3rpc/...
# ok  go.etcd.io/etcd/server/v3/mvcc               8.590s
# ok  go.etcd.io/etcd/server/v3/mvcc/backend       1.177s
# ok  go.etcd.io/etcd/server/v3/etcdserver/api/v3rpc
```

## 5. Simulator gaps found (etcd view)

1. **Go runtime threads** — plain `wb run` diverges; `--sched` alone diverges; with
   `GOMAXPROCS=1` the 6-thread server tree is stable enough to finish the whole workload
   (same recipe as CoreDNS, `docs/apps/coredns.md`).
2. **Netlink dumps leaked host state** — Go's `net` package enumerates interfaces/routes
   via `AF_NETLINK` (`RTM_GETROUTE`/`RTM_GETADDR`); the `recvfrom` of the 3692-byte dump
   was digested as data, and two reps differed at event 939. Fixed in the tracer by
   tagging `AF_NETLINK` recvfrom as `data=netlink` (with a constant logged length).
3. **`/proc/*/stat` read length leaked** — the same `/proc/stat` read returned 1676 vs
   1677 bytes; fixed by logging a constant length for proc-volatile reads.
4. **epoll readiness vs virtual timeout** — first divergence at event 1450
   (`epoll_pwait timeout=68` returns 0 vs 1). Needs a deterministic readiness order model;
   the outcome also flips between runs (one invocation matched at 15620 events).
5. **`path=` disk.errno did not match on a write** issued by the Go runtime (fd opened on
   another thread); the sequence-based `at=` fault fires as expected.
6. **teardown** — after `workload done` the driver exits; on `aa38077` the tracer reaped
   the etcd child and a clean `exit=0` trace sometimes ends with a
   `# seed-event sched.deadlock at=<last>` note. On `1eb5d0b` (newer serial-lane commits)
   the driver Exiting with a live etcd child leaves `tracesample` waiting (the normal run
   did not finish within 90 s), while the fault run — where etcd dies first — completes
   in 12 s; the `SIGKILL`-before-exit variant completes in ~1.4 s (see CoreDNS round 2).

## Round 2 — tracer fixes on current main (2027-01-01)

Two serial-lane tracer fixes (same commit as the CoreDNS round 2):

1. **Teardown with a live traced child** — on root exit every remaining tracee (any thread
   group) is killed before the trace ends; `wb run` returns instead of blocking on the
   live etcd child.
2. **Finite epoll timeouts are virtual** — `epoll_pwait`/`epoll_wait` with a positive
   timeout wait infinitely in the kernel and time out on the virtual clock (suppressed
   `SIGURG` wake, `-EINTR` → `0`).

Re-run on main `20d32e1` + these fixes, `GOMAXPROCS=1 GOGC=off GODEBUG=asyncpreemptoff=1
--sched --seed 7 --repeat 2`:

| run | result | hash |
|---|---|---|
| normal put/get/watch | completes in 3.9–14 s (was 2m10s), both reps exit 0 with all ops ok, **DIVERGED** at event 1456 (`A: read fd=13 ... \| 142` vs `B: epoll_pwait timeout=0 \| 1`; 3184 vs 3307 ev); earlier at event 1509/1648, and one run at event 7 (right after `clone`) | `bda7af05025b0ab5` vs `59a4acaa18b8f521` |
| WAL EIO fault (`at=1104 ops=3`) | **MATCH** events=9141 exit=3 | `e523d9b6ee4b36e4` |

**What closed:** the event-1450 divergence (`epoll_pwait timeout=68` returning 0 vs 1) is
gone — no finite-timeout epoll races the kernel any more. **What remains:** the serial
lane parks blocking syscalls at entry and reaps kernel completions by wall-time polling
when no tracee is ready; between Go runtime threads that issue short non-blocking syscalls
(`epoll_pwait(0)`, non-blocking `read`, `accept4`), the pick order is wall-time dependent.
The divergence index moves between runs (7 … ~1650) while the workload output is
identical. Named limitation; closing it needs a deterministic kernel-completion/readiness
order model.

## Round 3 — deterministic readiness order (2027-01-02)

Same three serial-lane rules as the CoreDNS round 3 (`harness/src/detsim_ptrace.c`):

1. **Non-blocking syscalls are never parked** (`epoll_wait`/`epoll_pwait` timeout 0,
   `poll`/`ppoll` timeout 0, `WNOHANG` waits, I/O on `O_NONBLOCK` or regular-file fds run
   to completion as one synchronous event).
2. **Kernel completions are serviced in submit order** — only the parked tracee with the
   smallest syscall sequence number is waited for (tie-break: tracee ordinal).
3. **Expired virtual timeouts are serviced first** (suppressed `SIGURG`, `-EINTR` → 0),
   and tracees killed at `exit_group` are reaped by the tracer so no dead thread group
   keeps the oldest sequence number.

Re-run on main `049f7dc` + these fixes (`GOMAXPROCS=1 GOGC=off GODEBUG=asyncpreemptoff=1
--sched --seed 7 --repeat 3`, plus a second invocation; seed-8 run and both fault runs
with `--repeat 2`):

| run | result | hash |
|---|---|---|
| normal put/get/watch (all ops ok, exit 0) | **MATCH** across 3 reps: events=3302 | `acb4e7eeb19e3f5a` |
| seed 8 normal | **MATCH**, events=3324 | `435a43d26359104d` |
| WAL EIO fault (`disk.errno at=1104 count=1 errno=5 ops=3`) | **MATCH**, exit 3 (`READY status=-1`, fatal `file sync error` log) | `89bcc44fa8e8904f` (events=9129) |

`harness/tests/sanity.sh`: 25 passed, 0 failed. Pins hold for a fixed commit + toolchain;
a tracer change re-mints them (the 200 ms stalled-syscall fallback added for the RabbitMQ
re-run moved the seed-7/8 and fault hashes, hence the values above).

## Pin refresh on merged `main` (2027-01-02)

After merging upstream tracer commits `de19871` (pid-owned resources / wait4 status for
forked children) and `48e4c7f` (sysinfo loads) into `f346b42`, the pins were re-minted on
`egress-a` with the merged tracer (`--sched --seed 7 --fresh-cwd`): see the table above
for the current hashes. Event counts that moved: etcd 3408→3386 (seed 8 3441→3324, fault
9128→9129), CoreDNS fault unchanged at 8636, Kafka 4263→4393, Node 2351→2352.

## Round 7 — blocking waits in the serial lane (2027-01-02)

The lane no longer polls: `ds_wait_pid_ms()` blocks in `waitpid(pid, 0)` on the single
tracee it is waiting for, with a `setitimer(SIGALRM)` budget (1 s for the running tracee,
2 ms steps for a parked candidate, and a 1 ms fallback to the next completed syscall),
instead of `waitpid(WNOHANG) + usleep(1000)` loops.

Measured effect (MinIO Go boot, same seed/command): ~37 ev/s before, **~420 ev/s** now
(37,735 events in 90 s), and the etcd/CoreDNS/Kafka/Node runs are unchanged in event
counts apart from the re-minted hashes below. `harness/tests/sanity.sh`: 25 passed,
0 failed.

# CoreDNS under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
CoreDNS **1.12.1** official release binary (`coredns_1.12.1_linux_amd64.tgz`,
`linux/amd64, go1.24.1, 707c7c1`). World-balance `main` `aa38077` plus the tracer fixes
below, FTLC 0.5.11 x64-linux.

## 1. Install and workload driver

```sh
cd ~/wb-etcd
curl -fsSL -o coredns.tgz \
  https://github.com/coredns/coredns/releases/download/v1.12.1/coredns_1.12.1_linux_amd64.tgz
tar xzf coredns.tgz && mv coredns bin/
~/wb-etcd/bin/coredns -version
# CoreDNS-1.12.1
# linux/amd64, go1.24.1, 707c7c1
```

Driver: [`apps/coredns/coredns_driver.c`](../../apps/coredns/coredns_driver.c). It writes a
Corefile and a zone file in the fresh cwd, forks `coredns -conf Corefile`, waits until the
TCP listener accepts, sends six UDP DNS queries, prints the answers, and exits (the tracer
reaps the server — see §5.3).

```
.:10530 {
    file db.example.test example.test
    errors
}
```

```
$ORIGIN example.test.
$TTL 3600
@ IN SOA ns.example.test. hostmaster.example.test. 1 7200 1800 1209600 3600
@ IN NS ns.example.test.
ns IN A 10.0.0.53
web IN A 10.10.0.1
api IN A 10.10.0.2
```

Native smoke:

```sh
~/ftlc-x64-linux -std=gnu++23 -O2 -o coredns_driver apps/coredns/coredns_driver.c
rm -rf /tmp/cd_nat && mkdir /tmp/cd_nat && cd /tmp/cd_nat
~/wb-etcd/apps/coredns_driver ~/wb-etcd/bin/coredns 10531
# READY
# Q 0 web.example.test A rcode=0 an=1 ip=10.10.0.1
# Q 1 api.example.test A rcode=0 an=1 ip=10.10.0.2
# Q 2 ghost.example.test A rcode=3 an=0 ip=
# Q 3 web.example.test AAAA rcode=0 an=0 ip=
# Q 4 ns.example.test A rcode=0 an=1 ip=10.0.0.53
# Q 5 web.example.test A rcode=0 an=1 ip=10.10.0.1
```

## 2. CoreDNS under `wb run --seed 7` — MATCH

CoreDNS is a Go binary; its runtime creates several OS threads. The serial scheduler needs
`--sched`, and with the default `GOMAXPROCS=8` the Go thread interleaving still diverges
(first difference `gettid`/`clock_gettime`). **`GOMAXPROCS=1` + `--sched` is deterministic**
for this workload.

```sh
cd ~/wb-etcd/world-balance
GOMAXPROCS=1 ./wb run --seed 7 --sched --fresh-cwd --repeat 2 --trace-dir /tmp/cdw7 -- \
  ~/wb-etcd/apps/coredns_driver ~/wb-etcd/bin/coredns 10530
# rep1   exit=0   events=1329 hash=aeed0dcdd8192f15
# rep2   exit=0   events=1329 hash=aeed0dcdd8192f15
# diff  rep1 vs rep2: MATCH events=1329 hash=aeed0dcdd8192f15 exit_A=0 exit_B=0
# RESULT: MATCH
```

All six query answers are in `rep1.out` (same as the native smoke above) and end with
`workload done`.

Smoke variants:

| run | seed | result | hash |
|---|---|---|---|
| serving driver, `GOMAXPROCS=1 --sched --repeat 2` | 7 | **MATCH** events=1329 exit=0 | `aeed0dcdd8192f15` |
| `coredns -version`, `GOMAXPROCS=1 --sched` | 7 | **MATCH** events=770 | `db9a8dd97d706bc3` |
| `coredns -version`, plain `--repeat 2` (no `--sched`) | 7 | DIVERGED at event 159 (`gettid` / `clock_gettime`) | — |
| `coredns -version`, `--sched` without `GOMAXPROCS=1` | 7 | DIVERGED at event 259 (`nanosleep` vs `mmap`) | — |

## 3. Fault injection — MATCH

`disk.errno` EIO on the zone file read (`ops=8` = read/pread), path-scoped so it fires on
the first read of `db.example.test` regardless of the scheduling sequence number:

```sh
./wb seed new --seed 7 \
  --disk-errno EIO@1,8,count=1,path=db.example.test --out /tmp/cd_fault.seed
# seed=7 / disk.errno at=1 count=1 errno=5 ops=8 path=db.example.test  hash=83138bf3843b417a

./wb run --seedfile /tmp/cd_fault.seed --sched --fresh-cwd --repeat 2 --trace-dir /tmp/cdf5 -- \
  ~/wb-etcd/apps/coredns_driver ~/wb-etcd/bin/coredns 10530
# rep1/rep2 exit=137 events=857 hash=941140eee9515865
# diff rep1 vs rep2: MATCH events=857 ... RESULT: FAILED — target exit=137 (sched.deadlock)
```

The fault fires on the read at sequence 856 (`# seed-event disk.errno at=1 errno=5 ops=8 seq=856`);
CoreDNS logs `plugin/file: file "db.example.test" has no SOA record for origin example.test.`
and exits without loading the zone. The driver then loops on connect; the blocking connect
is never woken by the serial lane, so the trace ends with
`# seed-event sched.deadlock at=857` (harness exit 137) — identical in both reps (MATCH).
Pass `--expect-exit 137` to make this a PASS. The workload outcome (zone load refused,
server down) is what the fault intends.

## 4. Upstream test suite slice (CoreDNS v1.12.1 source)

```sh
cd ~/wb-etcd && git clone --depth 1 -b v1.12.1 https://github.com/coredns/coredns.git coredns-src
cd coredns-src
go test -count=1 ./plugin/hosts/... ./plugin/file/... ./plugin/cache/... \
  ./plugin/errors/... ./plugin/log/... ./core/dnsserver/...
# ok  github.com/coredns/coredns/plugin/hosts      0.009s
# ok  github.com/coredns/coredns/plugin/file       0.075s
# ok  github.com/coredns/coredns/plugin/file/tree  0.008s
# ok  github.com/coredns/coredns/plugin/cache      1.018s
# ok  github.com/coredns/coredns/plugin/cache/freq 0.002s
# ok  github.com/coredns/coredns/plugin/errors     0.007s
# ok  github.com/coredns/coredns/plugin/log        0.006s
# ok  github.com/coredns/coredns/core/dnsserver    0.007s
```

(The Go toolchain auto-upgraded to go1.23.7 for the `go 1.23.0` module.)

## 5. Simulator gaps found (CoreDNS view)

1. **Go runtime threads need `GOMAXPROCS=1` + `--sched`.** Plain `wb run` diverges
   (`gettid`/`clock_gettime` at event 159); `--sched` alone diverges (event 259). With one
   P (`GOMAXPROCS=1`) the remaining runtime threads (sysmon, netpoll, GC) are stable and
   the serving workload matches at 1329 events.
2. **`/proc/<pid>/stat` read length leaked.** The tracer normalized the read *digest* for
   `/proc/meminfo` and `/proc/*/stat` (`data=proc`) but logged the raw return length, which
   differed by one byte between reps (`read ... data=proc|1677` vs `|1676`) because the
   host's `/proc/stat` jiffy digits move. Fixed by logging a constant length for
   proc-volatile reads (see the `etcd.md` §5 for the shared fixes).
3. **Graceful teardown of the Go server deadlocks.** SIGTERM makes CoreDNS run its signal
   handler and hang under the serial lane (`sched.deadlock`), and SIGKILL leaves Go
   threads parked in futex so the tracer's deadlock detector needs its 5 s poll and then
   ends with exit 137. The driver therefore exits right after its queries and lets the
   tracer reap the server, which gives a clean `exit=0` MATCH.
4. **Blocking connect is not woken after the server exits.** In the fault run the server
   exits before listening; the driver's subsequent blocking `connect` never completes and
   the trace ends with `sched.deadlock` (exit 137) rather than a clean connect error.

## Round 2 — tracer fixes on current main (2027-01-01)

Two tracer fixes in the serial lane (same commit as the etcd round 2):

1. **Teardown with a live traced child.** When the root tracee exits, the serial lane now
   kills every remaining tracee (any thread group) before ending the trace. A live
   CoreDNS child no longer keeps the captured stdout pipe open, so `wb run` returns
   instead of hanging after the trace hash is written.
2. **Finite epoll timeouts are virtual.** `epoll_pwait`/`epoll_wait` with a positive
   timeout now pass an infinite wait to the kernel and keep the deadline on the virtual
   clock; when the deadline passes the tracee is woken by a suppressed `SIGURG` and the
   `-EINTR` return is turned into `0` (timeout). A poll timeout no longer races the
   real-time arrival of an event from another tracee.

Re-run on main `20d32e1` + these fixes (`GOMAXPROCS=1 --sched --seed 7 --repeat 2`):

| run | result | hash |
|---|---|---|
| serving workload | completes in 1.4 s, both reps exit 0, all 6 answers printed, **DIVERGED** at event 1006 (`A: recvmsg fd=7 ... -11` vs `B: epoll_pwait timeout=0 \| 2`; 1244 vs 1248 ev); another run at event 736 (`epoll_pwait timeout=0 \| 0` vs `accept4 ... -11`, 941 vs 938 ev) | `4eabd3970d2ff750` vs `4982eaa82280ef2b` |
| zone-read EIO fault | **MATCH** events=8583 exit=3 (driver returns 3 cleanly; no `sched.deadlock`) | `c99a8b2321f0b06c` |

**Residual limitation (named).** The serial lane parks blocking syscalls at entry and only
reaps kernel completions by wall-time polling when no tracee is ready. With several Go
runtime threads issuing short non-blocking syscalls (`epoll_pwait(0)`, non-blocking
`read`/`accept4`), the pick order between two tracees whose syscalls completed in the
kernel is wall-time dependent. The divergence index moves between runs (7 … ~1650) even
though the workload output is identical. Repro: the serving command above; rep1 vs rep2.
Closing it needs a deterministic kernel-completion/readiness order model, not a driver
change.

## Round 3 — deterministic readiness order (2027-01-02)

The round-2 residual limitation is closed by three rules in the serial lane
(`harness/src/detsim_ptrace.c`):

1. **Syscalls that cannot block are never parked.** `epoll_wait`/`epoll_pwait` with
   timeout 0, `poll`/`ppoll` with timeout 0, `wait4`/`waitid` with `WNOHANG`, and any
   `read`/`write`/`connect`/`accept`/`recv*` on a non-blocking fd (kernel `O_NONBLOCK`
   from `/proc/<pid>/fdinfo`, regular file, or `/dev/null`) run to completion inside the
   kernel and are logged as one synchronous event, so the pick order no longer depends on
   when the kernel got around to them.
2. **Kernel completions are serviced in submit order.** When every tracee is parked on a
   blocking syscall, `serial_parked_stop()` only asks `waitpid(WNOHANG)` about the parked
   tracee with the smallest syscall sequence number (tie-break: tracee ordinal). The
   oldest outstanding syscall always completes first, so a completion that happens to
   arrive a few microseconds earlier in wall time can no longer be logged first.
3. **Expired virtual timeouts win over other completions.** A tracee woken by an expired
   virtual `epoll` deadline (suppressed `SIGURG`, `-EINTR` → `0`) is serviced before the
   submit-order step, so timeout vs. I/O ordering is fixed in the virtual timeline.
   Tracees killed at `exit_group` time are now reaped synchronously by the tracer, so a
   dead thread group can never hold the oldest sequence number and stall the lane.

Re-run on main `049f7dc` + these fixes (`GOMAXPROCS=1 GOGC=off GODEBUG=asyncpreemptoff=1
--sched --seed 7 --repeat 3`, plus a second invocation of the same command):

| run | result | hash |
|---|---|---|
| serving workload (6 queries, exit 0) | **MATCH** across 3 reps and across a second invocation: events=925 | `886620b562a7f30e` |
| seed 8 serving | **MATCH** 2/2, events=1004 | `506c7766db0b7768` |
| zone-read EIO fault (`disk.errno at=1 count=1 errno=5 ops=8 path=db.example.test`) | **MATCH** across 2 reps, exit 3 (`READY_FAIL` printed, server fatal log as expected) | `b8e874e217f279ca` (events=8636) |

`harness/tests/sanity.sh`: 25 passed, 0 failed. Pins are stable across invocations on the
same commit and toolchain; they are not portable across tracer changes (a fourth rule —
service the next completed syscall when the oldest outstanding one has not completed for
200 ms — was added for the RabbitMQ re-run and re-minted these pins).

## Pin refresh on merged `main` (2027-01-02)

After merging upstream tracer commits `de19871` (pid-owned resources / wait4 status for
forked children) and `48e4c7f` (sysinfo loads) into `f346b42`, the pins were re-minted on
`egress-a` with the merged tracer (`--sched --seed 7 --fresh-cwd`): see the table above
for the current hashes. Event counts that moved: etcd 3408→3386 (seed 8 3441→3453, fault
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

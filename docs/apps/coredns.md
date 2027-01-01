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

## Round 2 — `1eb5d0b` (newer serial-lane commits)

The measurements above are on `aa38077` + the two tracer normalizations. On `main`
`1eb5d0b` the serial-lane commits (parking blocking syscalls at entry, event-loop
poll parking, sleeper wake ordering) change the behaviour of the same driver:

- Without killing the child before exit the trace finishes at ~252–253 events with
  `exit=0` but `tracesample` keeps waiting on the live CoreDNS child and the `wb run`
  does not return within 60–150 s.
- Adding `kill(pid, SIGKILL)` right before the driver's exit makes the run finish in
  1.4 s, but the trace diverges at event 400
  (`epoll_pwait timeout=0 | 0` vs `read fd=4 cnt=4091 | 0`), 1254 vs 1236 events
  (`d47f99d2d63138ac` vs `812848ab3dcb6ec8`).

So on the newest main the CoreDNS serving workload is back to DIVERGED and needs the
same epoll-readiness / thread-teardown work as the etcd pilot.

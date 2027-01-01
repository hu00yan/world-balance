# Real application pilot — TiDB v8.5.8 (distributed SQL)

> C++ port check (2027-01-01, egress-b): the workload is a self-contained C++ MySQL
> text-protocol client (`docs/apps/scripts/tidb-wbsql.cpp`, no go-sql-driver). Against the real
> TiDB v8.5.8 cluster (pd + tikv + tidb from the resolved `tidb-lockstep/rootfs`) it prints the
> pinned values: seed 7 twice → `SQL rows=56 sum=142407259995908931920 k0=38 hash=f374306a7193429b`,
> seed 8 → `hash=d53af8a83f015af6`. The `/init` guest init and the clock coordinator are C++
> too (`tidb-guestinit.cpp`, `tidb-clock-coord.cpp`); they need the 4-guest initrds built by
> `tidb-build-initrd.sh` (which expects the TiDB binaries on that host) and were not re-run.
> `tidb-clock-coord` HTTPS-free QMP/serial paths follow the same code as `raft_coord3`, which
> is verified.

Run 2027-01-01 on `egress-b` (x86_64, 8 vCPU, 31 GB, KVM). Installed with the
standard TiUP distribution (`tiup` 1.17.2 + `tiup playground` components,
v8.5.8):

```sh
curl -sSf https://tiup-mirrors.pingcap.com/install.sh | sh -s   # TIUP_HOME=~/wbapps-p1/tiup
tiup playground v8.5.8 --db 1 --pd 1 --kv 1 --without-monitor --host 127.0.0.1
# pd-server 138 MB, tikv-server 518 MB, tidb-server 294 MB (v8.5.8 linux/amd64)
```

Standard 3-node cluster (PD + TiKV + TiDB) with the real MySQL protocol on
`127.0.0.1:4000`.

**Result: the native cluster serves the workload deterministically (same seed
twice, identical hash). The multi-node lockstep path (`cluster/` guest
coordinator style, 4 QEMU guests on one shared virtual clock) boots and forms
the cluster with tight gating (max skew 22–28 ms, up to 210 s virtual), but no
SQL result is produced there: the client guest and the L2 relay are fine (the
client reaches PD and TiKV as soon as they listen, and gets TCP RSTs back from
the TiDB guest), while TiDB's own bootstrap fails under the shared clock (TSO
latency of seconds, TiKV region Prewrite `no replica available`, then
`context deadline exceeded` FATAL) before tidb-server ever binds :4000 — see
the correction below. The upstream Go test suite (`pkg/parser`, 125 tests)
passes under `wb run` in both repetitions but the trace diverges (Go runtime
threads + pointer-argument digests).**

## Native 3-node cluster + SQL workload

Workload `docs/apps/scripts/tidb-wbsql.cpp` (go-sql-driver/mysql): drop/create
database, `CREATE TABLE t(id INT PRIMARY KEY, k VARCHAR(32), v BIGINT)`, 64
rows from `splitmix64(seed+i)`, a transaction updating 16 rows, delete
`id >= 56`, ordered scan FNV-1a, `SUM(v)` as string, `COUNT`.

```sh
./wbsql "root@tcp(127.0.0.1:4000)/?timeout=10s&readTimeout=20s&writeTimeout=20s" 7
./wbsql "root@tcp(127.0.0.1:4000)/?timeout=10s&readTimeout=20s&writeTimeout=20s" 7
./wbsql "root@tcp(127.0.0.1:4000)/?timeout=10s&readTimeout=20s&writeTimeout=20s" 8
```

```text
SQL rows=56 sum=142407259995908931920 k0=38 hash=f374306a7193429b
SQL rows=56 sum=142407259995908931920 k0=38 hash=f374306a7193429b
SQL rows=56 sum=143139670996048256360 k0=38 hash=d53af8a83f015af6
```

Same seed → identical hash; seed 8 differs.

## Multi-node lockstep path (`cluster/` guest coordinator, 4 QEMU guests)

Built like the Raft demo (`cluster/raft/raft_coord3.cpp`), extended to the
real TiDB components:

- `docs/apps/scripts/tidb-guestinit.cpp` — static Go `/init`: mounts
  proc/sys/devtmpfs + tmpfs on `/data`, loads the Alpine 6.6.134 virtio-net
  modules, sets `eth0` (10.0.0.1..4) + brings `lo` up, starts one **unmodified**
  component (`pd-server`, `tikv-server`, `tidb-server`; `wbsql` on the client
  guest), and runs the `/dev/ttyS1` governor JSON protocol
  (`hello` / `sync` / `runto <ns>` / `done`) in a goroutine.
- `docs/apps/scripts/tidb-clock-coord.cpp` — launches 4 QEMU guests
  (pd 1 GB, tikv 4 GB, tidb 3 GB, client 512 MB), L2 socket-netdev relay,
  advances a shared deadline `D` in 100 ms slices: `cont` every guest, send
  `runto base+D`, QMP-`stop` it when the governor reports `done`.
- per-role initrds: Alpine `vmlinuz-virt` 6.6.134 + modules + host glibc libs +
  the component binary (`docs/apps/scripts/tidb-build-initrd.sh`).
- QEMU: `-machine pc -accel tcg,thread=single -smp 1 -icount shift=0,sleep=on,align=off
  -cpu Haswell-noTSX,-rdrand,-rdseed -rtc base=2000-01-01T00:00:00
  -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog role=… id=… ip=…"`.

```sh
cd ~/wbapps-p1/tidb-lockstep
docs/apps/scripts/tidb-clock-coord --out out/run_e --max-virtual-ms 40000 --slice-ms 100 --max-wall-s 600
```

Measured (run e, 2026-01-01):

```text
PROGRESS D=2000 wall_s=19.3 ats={0: 2000002500, 3: 2000002892, 2: 2000003592, 1: 2000003082}
...
PROGRESS D=40000 wall_s=384.9 ats={1: 40000003530, 3: 40000003511, 0: 40000003096, 2: 40000004612}
GATED wall_s=384.9 virtual_ms=40000 max_skew_ms=28.41
GATED_RESULT FAIL no SQL result
```

What did happen inside the gated guests:

- PD: elected, etcd member list, `cluster is not bootstrapped` → serves :2379.
- TiKV: connected to PD, created `/data/tikv` engines, `disk usage
  Normal->AlmostFull` warning (tmpfs 6 GB) and kept running.
- TiDB: `loaded config {"host":"0.0.0.0","advertise-address":"10.0.0.3","port":4000,…}`,
  registered a TiKV store, ran DDL (`CREATE DATABASE IF NOT EXISTS mysql`,
  `CREATE TABLE mysql.user …`, region splits) — all with virtual-clock log
  timestamps (`2000/01/01 00:01:xx`).
- Client: `wbsql` retried `10.0.0.3:4000` for the whole 40 s virtual budget.
  PD's etcd health proxy also logged `dial tcp 10.0.0.3:4000 i/o timeout`
  (20 times).
- A dial diagnostic in the client guest (probe 7, no client traffic) shows
  dials failing:

```text
DIAG dial 10.0.0.1:2379 ERR dial tcp 10.0.0.1:2379: i/o timeout
DIAG dial 10.0.0.2:20160 ERR dial tcp 10.0.0.2:20160: i/o timeout
DIAG dial 10.0.0.3:4000 ERR dial tcp 10.0.0.3:4000: connect: connection refused
DIAG dial 10.0.0.2:2379 ERR dial tcp 10.0.0.2:2379: connect: no route to host
icmp: detected local route for 10.0.0.4 during ICMP sending, src 10.0.0.1
```

The original reading of this ("the 4th guest cannot reach the first three")
was wrong — corrected below.

### Correction: the L2 relay is fine; the run was too short (2027-01-01 follow-up)

The relay (`tidb-clock-coord.py` `relay_start`: one TCP listener per guest,
4-byte length-prefixed Ethernet frames, each frame broadcast to the other
three; QEMU `-netdev socket,connect=`) is a working L2 hub. A repeated dial
diagnostic in the client guest (8 rounds: 1 s, then every 10 s, 3 ports each)
shows the client reaching the cluster as soon as the servers listen:

```text
DIAG round=0 dial 10.0.0.1:2379 ERR dial tcp 10.0.0.1:2379: i/o timeout   # pd not up yet (listens at ~23 s)
DIAG round=1 dial 10.0.0.1:2379 ERR dial tcp 10.0.0.1:2379: i/o timeout
DIAG round=2 dial 10.0.0.1:2379 OK                                        # client -> PD works
DIAG round=2 dial 10.0.0.2:20160 ERR ... connection refused
DIAG round=2 dial 10.0.0.3:4000 ERR ... connection refused
DIAG round=3 dial 10.0.0.1:2379 OK
DIAG round=3 dial 10.0.0.2:20160 OK                                       # client -> TiKV works
DIAG round=3 dial 10.0.0.3:4000 ERR ... connection refused
...
DIAG round=7 dial 10.0.0.1:2379 OK
DIAG round=7 dial 10.0.0.2:20160 OK
DIAG round=7 dial 10.0.0.3:4000 ERR ... connection refused                # tidb-server still not listening
```

`connection refused` is a TCP RST coming *back* from the TiDB guest (nothing
bound on :4000 yet), so the path client → 10.0.0.3 works in both directions.
The `icmp: detected local route …` lines are the guest kernel's
`icmp_route_lookup` warning (net/ipv4/icmp.c) for the RST/ICMP replies, not a
routing failure.

The real gap was budget: pd-server starts listening at ~23 s guest time,
TiKV/TiDB only wait for PD (`waitTCP 10.0.0.1:2379`) and tidb-server logs
`loaded config … port 4000` at ~38 s; the client's own wbsql DSN used
`timeout=10s`, so only ~2 dial attempts fit in the 40 s virtual run, and
TiDB's bootstrap (`doDDLWorks` → `doDMLWorks`, i.e. the ~39 system-table DDL
jobs plus the bootstrap rows) was still running at D = 90 s.

With the DSN dial timeout lowered to 2 s and the virtual budget raised:

```sh
python3 tidb_clock_coord.py --out out/run_f --max-virtual-ms 90000  --slice-ms 250 --max-wall-s 1500
python3 tidb_clock_coord.py --out out/run_h --max-virtual-ms 210000 --slice-ms 250 --max-wall-s 3600
```

```text
run_f: PROGRESS D=90000 wall_s=855.3 ... GATED max_skew_ms=26.55  GATED_RESULT FAIL no SQL result
       tidb-server: DDL jobs 1..39 done at guest t=67.9 s, then WARN
       "get timestamp too slow" (31 ms .. 6 s) and INFO "throwing pseudo region
       error due to no replica available" [req-type=Prewrite] [region id:26]
       at guest t=105 s; the SQL port is never opened inside D=90 s.

run_h: GATED wall_s=1922.8 virtual_ms=210000 max_skew_ms=22.11  GATED_RESULT FAIL no SQL result
       [2000/01/01 00:02:24.242] [FATAL] [bootstrap.go:3818] ["mustExecute error"]
         [error="[10.0.0.2:20160](1) context deadline exceeded"]
       COMPONENT_EXIT role=tidb err=exit status 1 / COMPONENT_RESTART role=tidb n=1
       second pass re-runs the bootstrap (40 CRUCIAL OPERATION tables by guest
       t=187 s) and hits the same Prewrite "no replica available" at t=225 s.
```

So the relay and the client guest are fine, and the lockstep gate itself is
tight (max skew 22–28 ms over up to 210 s virtual), but the SQL client still
gets no answer: **TiDB's own bootstrap (`doDMLWorks`) does not complete under
the shared clock.** Its transactions see TSO latency of seconds and TiKV
region errors (`no replica available`, Prewrite), and `mustExecute` hits
`context deadline exceeded` and FATALs tidb-server before it ever binds :4000,
so wbsql keeps re-dialling while the guest init restarts the server.

The reference result stays the native cluster's seed-7 hash
`f374306a7193429b`; no SQL hash was produced from the lockstep lane.

### Gate / platform findings from the lockstep attempt

1. **`-icount sleep=off` (the Raft demo's setting) is unusable for a busy
   component.** Guests whose process is momentarily idle get their virtual clock
   warped forward: at D = 50 ms, `at` was 3145 ms (tikv), 3608 ms (tidb),
   27 708 ms (client) instead of 50 ms. With `sleep=on` the same run gives
   100/100/100/103 ms (max skew 3 ms), and 40 s virtual in 400 slices keeps
   max skew 28 ms.
2. **`-cpu qemu64,-rdrand,-rdseed` (the Raft demo's CPU) kills TiKV**:
   `tikv-server` dies with `signal: illegal instruction` (needs SSE4.2 /
   POPCNT). `Haswell-noTSX,-rdrand,-rdseed` runs it; the CPU model must be
   pinned for determinism.
3. **Guest network:** `lo` must be brought up in the guest init (the Raft guest
   never needed it); without it the PD → TiDB / client → TiDB dials time out
   and nothing listens on the loopback side. With `lo` up the cross-guest
   listener is reachable as soon as the server binds (see the correction
   above); the earlier "unreachable" reading was a virtual-budget artefact.
4. **Guest time is not a trace hash.** The lockstep lane reports only what the
   guests print; there is no per-guest hash of the internal state of
   PD/TiKV/TiDB (the Raft demo computes its own FSM hash in the workload).
   Seed sensitivity would have to be checked through the SQL results.

## Upstream test suite under world-balance

TiDB's `pkg/parser` is its own Go module (`go 1.25.12`, 125 top-level tests).

```sh
cd ~/wbapps-p1/tidb-src/pkg/parser
go test -v ./...                      # native
go test -c -o ~/wbapps-p1/parser.test .
```

Native: `ok github.com/pingcap/tidb/pkg/parser 0.293s` — **125 PASS, 0 FAIL**.

Under the ptrace lane (test binary run from the package dir so `testdata` is
found):

```sh
cd ~/wbapps-p1
~/wbapps/wb-src/wb run --seed 7 --repeat 2 \
  --cwd ~/wbapps-p1/tidb-src/pkg/parser --trace-dir ~/wbapps-p1/ptrace3 -- \
  ~/wbapps-p1/parser.test -test.v
```

```text
rep1 PASS=125 FAIL=0   exit=0   events=3090 hash=f97e275316bdf32f
rep2 PASS=125 FAIL=0   exit=0   events=3194 hash=3d0382a0dbff708c
DIVERGE event index 39 (A seq 39, B seq 39)
  A: 39|sched_getaffinity|a0=9c34b a1=20 a2=16dba30 a3=1|8
  B: 39|sched_getaffinity|a0=9c357 a1=20 a2=16dba30 a3=1|8
MISMATCH divergent_events=2975 events_A=3090 events_B=3194
RESULT: DIVERGED
```

With `--sched` the same command produced a 250,159-event `rep1.trace` in 100 s
and had not finished (killed at the timeout): the cooperative scheduler is
correct but very slow on the Go test workload.

### Gaps (upstream test suite)

1. **Go runtime thread interleaving without `--sched`**: the test binary runs its
   M threads untraced; the number of events differs (3090 vs 3194) and the
   `runtime.sched_getaffinity`/poller traffic reorders — 2975 differing events.
2. **Raw register arguments are digested for generic syscalls.** Event 39 is
   `sched_getaffinity(pid, cpusetsize, mask=NULL)`; the tracer digests the whole
   register file, so the Go heap-allocated mask pointer (`a0=0x9c34b` vs
   `0x9c357`) is part of the digest although the syscall never dereferences it.
   This is the very first divergence and would also hit any ASLR-off Go binary
   whose arena base differs by allocation order.
3. **`--sched` throughput**: 250k events in 100 s (≈2.5k events/s) on the Go
   test binary because every non-futex blocking syscall is a 50 ms watchdog
   park; full test suites are out of reach.
4. **Full `go test ./pkg/...`** was not run: the parent module pulls in the whole
   TiDB dependency graph and the first `go test ./pkg/util/...` attempt did not
   finish within a 240 s budget (compile + module downloads on the loaded box).
   Only the self-contained `pkg/parser` module was exercised.

## Files

- `docs/apps/scripts/tidb-wbsql.cpp`, `tidb-guestinit.cpp`,
  `tidb-clock-coord.cpp`, `tidb-build-initrd.sh`

## Round 2 re-test of `pkg/parser` under wb (main `105f9bc`, 2027-01-01, egress-b)

`wb` rebuilt from `105f9bc` (FTLC 0.5.11); same test binary and cwd:

```sh
~/wb-r2/wb run --seed 7 --repeat 2 --cwd ~/wbapps-p1/tidb-src/pkg/parser \
  --trace-dir ~/wbapps-p1/r2-parser -- ~/wbapps-p1/parser.test -test.v
```

```text
rep1   exit=0   events=18312  hash=4d22329b437af1c5   (139 PASS, 0 FAIL)
rep2   exit=0   events=16960  hash=48fc7e9a56e6d569   (139 PASS, 0 FAIL)
DIVERGE event index 39
  A: 39|1|sched_getaffinity|a0=a229b a1=20 a2=16dba30|8
  B: 39|1|sched_getaffinity|a0=a22da a1=20 a2=16dba30|8
MISMATCH divergent_events=18083 events_A=18312 events_B=16960
RESULT: DIVERGED
```

All 139 subtests pass in both reps (the suite is deterministic at the test level), but
the trace still diverges: with threads followed by default the event count grew
(3090→18k) and the first difference is still `sched_getaffinity` argument digest
(a Go-heap mask pointer value, 0xa229b vs 0xa22da). Gap 2 (pointer-valued arguments
hashed for generic syscalls) is therefore not closed for this syscall, and the Go
runtime thread interleaving (gap 1) remains. `--sched` was not retried on this suite
(previous attempt did 250k events in 100 s without finishing). The native 3-node
cluster and lockstep results above were not re-run.

### Follow-up fix: sched_getaffinity pid/pointer normalization

The first diff above (host PID + low heap pointer in `sched_getaffinity`) was fixed in
a follow-up tracer patch: for syscalls 203/204 the pid argument is mapped through the
tracee ordinal table and the mask pointer is normalized to `ptr`. Rebuild and rerun:

```text
rep1   exit=0   events=18702  hash=96aabc5a1637d55d   (139 PASS, 0 FAIL)
rep2   exit=0   events=18975  hash=3a6900ab6af1adf0   (139 PASS, 0 FAIL)
DIVERGE event index 206
  A: 206|1|clone3|a0=ptr a1=58 a2=ptr|1000001
  B: 206|1|clone3|a0=ptr a1=58 a2=ptr|2
MISMATCH divergent_events=18740
RESULT: DIVERGED
```

The first divergence moved from event 39 to event 206: Go runtime thread creation
(`clone3` return TID) ordering still differs between runs (gap 1). The suite still
passes 139/139 in both reps.


# Application pilots — index

App pilots and upstream-suite runs on real binaries, measured 2027-01-01 and 2027-01-02
(x86_64 Linux, FTLC 0.4.22–0.6.1). "Native result" is the suite's own baseline without the
simulator; "Simulator result" is `wb run --sched --seed 7 --repeat 2` on the same suite
(per-app commands and evidence in the linked docs). MATCH is the same-seed trace equality of
the two repetitions, not a test pass/fail; "DIVERGED" names the first divergent event.

| App | Upstream suite | Native result | Simulator result | MATCH? | Known gap |
|---|---|---|---|---|---|
| [nginx](nginx.md) | nginx-tests `prove -Ilib` (16-file core slice, 342 tests) | 16 files / 342 tests PASS (14 s) | `prove -Ilib addition.t`: exit 0, 8,889 ev, ~9 s; `autoindex.t`: exit 0, 7,566 ev; 6-file slice rep1: 117/120 subtests, 47,985 ev (~90 s), rep2 not finished in 260 s | **MATCH** `addition.t` `1e70de93ba8dcd0c`, `autoindex.t` `69eb90f5e4e4d6f5`; slice DIVERGED | ephemeral ports, `F_SETOWN` pid, siginfo sender pid and wait4 status fixed in `de19871`; prove loses child exit status on multi-file runs; `headers.t`/`stub_status.t` fail from real mtime vs virtual clock |
| [CPython 3.12](cpython.md) | `python3 -m test test_json` (170 tests, 1 skipped) | 1/1 file OK, 20.4 s | exit 0, 40,627 ev, 170 run / 1 skipped SUCCESS, ~2m20 for both reps | **MATCH** `2a4c4f2c4dbef414` | `sysinfo(2)` load average normalised in `48e4c7f`; regrtest worker children need wait4 status (`de19871`); earlier hang left in doc |
| [SQLite 3.45.1](sqlite.md) | Tcl `testfixture test/delete.test` (68 tests) | 0 errors out of 68 (0.06 s) | exit 0, 8,152 ev, 68 tests Ok; fault run `disk.errno EIO@400,count=1`: 8,155 ev, "5 errors out of 68", exit 1 | **MATCH** `1aaa1d2ca86ec5b9`; fault `19898772fb716c8d` | per-rep cwd basename still leaks to path args (`--cwd` shared fix in doc); seeded randomness in some test files |
| [Redis 7.0.15](redis.md) | `./runtest --single unit/type/string --clients 1` | all tests passed (7 s) | without `de19871`: Tcl `exec cat` failed on wait4 ECHILD (1,526 ev); after fix: rep1 stalls in `epoll_wait` at 8,576 ev, 200 s timeout | **no pin** | serial scheduler parks/starves the redis event loop in epoll_wait; Tcl exec wait fixed in `de19871` |
| [memcached 1.6.38](memcached.md) | `prove -Ilib t/00-startup.t t/touch.t t/bogus-commands.t t/issue_50.t` (27 tests) | 4 files / 27 tests PASS (9.6 s) | rep1 reaches 11,868 ev with the clock thread spinning in `clock_gettime`; no completion in 170 s | **no pin** | serial-scheduler clock thread spin under `--sched` (unchanged by the 2027-01-02 fixes) |
| [TiDB 8.5.8](tidb.md) | `pkg/parser` Go tests | 125 pass | 139 subtests pass both reps; trace DIVERGED at ev 39 (`sched_getaffinity`), after fix ev 206 (`clone3`) | DIVERGED | Go runtime thread interleaving, `clone3` TID ordering |
| [Envoy 1.40.2](envoy.md) | not run (Bazel + Clang) | — | ptrace lane not comparable (external client, 8.2k ev / 90 s) | no pin | in-trace client; `/proc`; kernel lane MATCH |
| [PostgreSQL 17.12](postgresql.md) | `pg_regress` (208/229 pass natively, 21 missing `regress.so`) | 208/229 | `initdb` exit 0, 68,310 ev after `99c1250`; `pg_regress` under wb not re-run since initdb fix | no pin | `regress.so` shared-lib gap; multi-process driver untraced before fix |
| [Kafka 3.x](kafka.md) | JVM smoke (`java -version --sched`) | — | JVM `-version` MATCH 4,263 ev; broker flow DIVERGED ev 144 (`/proc/stat`, `clone3`) | smoke MATCH `6bf5c1327e3ff5ed`; broker DIVERGED | `/proc`, `/sys` pass-through; JVM `/proc/self/maps` |
| [Node.js v22.23](nodejs.md) | `tools/test.py` slice of `test/parallel` (4/4 under wb, DIVERGED) | — | HTTP server+client workload MATCH 2,351 ev (`/proc/*/maps` reads recorded as `data=proc`) | **MATCH** `3001c3c55adcf587` | test slice not re-run |
| [DuckDB 1.1.3 / 2.0.1](duckdb.md) | ported SQL test runner sample (22 files) | — | 10 MATCH / 12 DIVERGED (thread teardown ev ~1315); `SELECT random()` DIVERGED (RDRAND) | 10/22 MATCH | libstdc++ RDRAND/RDSEED; Python runner multithread teardown |
| [Kubernetes v1.32](kubernetes.md) | sonobuoy quick not completed (stalled ~20 min) | — | pods MATCH on workers, same hashes; sonobuoy stalled | MATCH on pods | container getrandom; Go threads/signals; etcd real clock; CP not traceable |
| [etcd v3.5.21](etcd.md) | `client/v3` 6 pkgs, server `mvcc`/`mvcc/backend`/`api/v3rpc` | all ok | single node 3,386 ev MATCH with `GOMAXPROCS=1 --sched`; WAL EIO fault MATCH exit 3 | **MATCH** `76d130200d757fc6`; fault `89bcc44fa8e8904f` | Go runtime threads need `GOMAXPROCS=1`; path-scoped `disk.errno` miss |
| [CoreDNS 1.12.1](coredns.md) | `plugin/{hosts,file,cache,errors,log}` + `core/dnsserver` | all ok | 925 ev MATCH with `GOMAXPROCS=1 --sched`; zone-read EIO fault MATCH exit 3 | **MATCH** `886620b562a7f30e`; fault `b8e874e217f279ca` | Go teardown deadlock after SIGTERM; `GOMAXPROCS=1` |
| [MinIO](minio.md) | none run | — | round-5 idle-jump gate ends the 65-virtual-hour spin; long runs reached 440k ev in 3 h 20 min without `/minio/health/live` (progress, not stuck) | no pin | serial-lane wall time dominated by 1 ms `usleep` poll loops (~40 ev/s vs 43 µs/event tracer cost) — blocking waitpid is the fix |
| [RabbitMQ 3.12](rabbitmq.md) | CT suites not run | — | round-5 gate ends the BEAM `epoll_wait(-1)` live-lock; 721k ev in 4 h 36 min without an AMQP listen (no deadlock, no spin) | no pin | same wall-time cause; blocking waitpid on the candidate is the fix |
| [Docker 29.1.3](docker.md) | n/a | — | container workload outside the trace (CLI only 9 threads) | not MATCH | runtime outside trace (structural) |

Per-app docs (same links, with repro commands and evidence):

- [nginx.md](nginx.md) — single-process serving, nginx-tests baseline + single-file MATCH, pid/port/siginfo fixes.
- [cpython.md](cpython.md) — stdlib workload, `python -m test test_json` MATCH after sysinfo/wait4 fixes.
- [sqlite.md](sqlite.md) — FTLC-built SQLite workload, EIO on commit fsync, Tcl `delete.test` MATCH + fault.
- [redis.md](redis.md) — serving workload with RDB/AOF, `runtest` baseline, `--sched` epoll stall.
- [memcached.md](memcached.md) — memory-store workload, `prove` baseline, clock-thread spin.
- [tidb.md](tidb.md) — TiUP cluster, lockstep 4-guest attempt, `pkg/parser` suite.
- [envoy.md](envoy.md) — real proxy traffic on ptrace lane and deterministic kernel lane.
- [postgresql.md](postgresql.md) — primary + standby deployment, WAL fault, crash recovery, `pg_regress`.
- [kafka.md](kafka.md) — KRaft broker, JVM gap list (G1–G6).
- [duckdb.md](duckdb.md) — analytic parquet query, file DB, RNG root cause.
- [etcd.md](etcd.md) — single-node etcd put/get/watch, WAL EIO fault, `client/v3` + `mvcc` suites.
- [coredns.md](coredns.md) — CoreDNS zone serving, 6 UDP queries, zone-read EIO fault, plugin suites.
- [kubernetes.md](kubernetes.md) — kubeadm 3-node cluster, Chaos Mesh → seed → Pod runs; earlier k3s e2e in [../k8s-e2e-egress-a.md](../k8s-e2e-egress-a.md).

Supporting scripts for the pilots live in [`scripts/`](scripts/).

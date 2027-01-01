# DuckDB under world-balance (2027-01-01)

Application pilot for the v1.0 acceptance bar: install the standard DuckDB distribution on
Linux, run a real analytic workload over a real dataset, inject faults, run the upstream
SQL test corpus through a ported SQLLogicTest runner, and record the concrete simulator
gaps.

Machine: `egress-a` (x86_64, 8 vCPU, KVM), FTLC `0.4.22 (x64-linux)`. First measurements
were on `8cf9925`; a post-fix re-measure was taken on `origin/main` `105f9bc` (after the
tracer fixes `c578e21`, `87c7f14`, `99c1250`) — both are shown below.

## Versions and data

| component | version / size |
|---|---|
| DuckDB CLI (query runs, file DB) | **v1.1.3** (`19864453f7`), `duckdb_cli-linux-amd64.zip` 16,736,757 B |
| DuckDB CLI (thread experiment) | v2.0.1 (`8d78114e90`), 78,117,056 B |
| dukdb Python wheel (test runner) | `duckdb==1.1.3` (`pip --target /home/boxd/apps/pyduck113`) |
| DuckDB source (test corpus) | tag `v1.1.3`, tarball 90,800,098 B, 2,557 `test/sql/**/*.test` files |
| Dataset | NYC TLC `yellow_tripdata_2019-01.parquet`, **110,439,634 B** |

Setup commands (all on egress-a):

```sh
# DuckDB CLI v1.1.3 (v2.0.1 was fetched the same way from its release tarball)
python3 - <<'EOF'
import urllib.request, zipfile, io
url = "https://github.com/duckdb/duckdb/releases/download/v1.1.3/duckdb_cli-linux-amd64.zip"
data = urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "wb"}), timeout=120).read()
zipfile.ZipFile(io.BytesIO(data)).extractall("/home/boxd/apps/duckdb113")
EOF
# dataset
python3 - <<'EOF'
import urllib.request
u = "https://d37ci6vzurychx.cloudfront.net/trip-data/yellow_tripdata_2019-01.parquet"
open("/home/boxd/apps/data/yellow_tripdata_2019-01.parquet", "wb").write(
    urllib.request.urlopen(urllib.request.Request(u, headers={"User-Agent": "Mozilla/5.0"}), timeout=120).read())
EOF
```

## 1. Representative workload — same seed twice -> MATCH

Query (single-threaded config, real 7-month NYC taxi parquet):

```sql
SET threads=1;
SELECT passenger_count, count(*) AS trips, round(avg(trip_distance),4) AS avg_dist,
       round(sum(total_amount),2) AS total
FROM read_parquet('yellow_tripdata_2019-01.parquet')
WHERE trip_distance > 0 GROUP BY 1 ORDER BY 1;
```

```sh
cd /home/boxd/wbapps
./wb run --seed 7 --sched --cwd /home/boxd/apps/data -- \
  /home/boxd/apps/duckdb113/duckdb :memory: -c "SET threads=1; SELECT passenger_count, count(*) AS trips, round(avg(trip_distance),4) AS avg_dist, round(sum(total_amount),2) AS total FROM read_parquet('yellow_tripdata_2019-01.parquet') WHERE trip_distance > 0 GROUP BY 1 ORDER BY 1;"
```

```
seed   7  plan=0b05667c08e0cfc2  events=0
rep1   exit=0   events=1685 hash=2a360bcc084b95a0 events=1685 exit=0
rep2   exit=0   events=1685 hash=2a360bcc084b95a0 events=1685 exit=0
diff  rep1 vs rep2: MATCH events=1685 hash=2a360bcc084b95a0 exit_A=0 exit_B=0
RESULT: MATCH
```

`--sched` is required: without it the first divergence is `clone3`/`connect` (see gaps 1
and 3). Result rows: `0.0|115642|2.6914|1746985.7`, `1.0|5414214|2.8008|83818883.05`, …,
`NULL|28350|10.7189|1424675.4`.

### Persistent (file-backed) deployment

Create a real DuckDB database from the parquet, query it, checkpoint — fresh cwd per
repetition so the file state starts empty:

```sh
rm -rf /home/boxd/apps/dbfrun && mkdir -p /home/boxd/apps/dbfrun
./wb run --seed 7 --sched --fresh-cwd --cwd /home/boxd/apps/dbfrun -- \
  /home/boxd/apps/duckdb113/duckdb trips.duckdb -c \
  "SET threads=1; CREATE TABLE trips AS SELECT passenger_count, trip_distance, total_amount FROM read_parquet('/home/boxd/apps/data/yellow_tripdata_2019-01.parquet') WHERE trip_distance > 0; SELECT count(*), round(avg(trip_distance),4) FROM trips; CHECKPOINT;"
```

```
rep1   exit=0   events=2095 hash=5d2fd977e1199157 events=2095 exit=0
rep2   exit=0   events=2095 hash=5d2fd977e1199157 events=2095 exit=0
diff  rep1 vs rep2: MATCH events=2095 hash=5d2fd977e1199157 exit_A=0 exit_B=0
RESULT: MATCH
```

## 2. Fault injection

Seed (`wb seed new --seed 7 --disk-errno EIO@1100,count=1 --out /home/boxd/apps/fault_eio.seed`,
canonical `disk.errno at=1100 count=1 errno=5 ops=15`, plan hash `39993afc46bc0651`):

```sh
./wb run --seedfile /home/boxd/apps/fault_eio.seed --sched --cwd /home/boxd/apps/data -- \
  /home/boxd/apps/duckdb113/duckdb :memory: -c "…same query…"
rep1   exit=1   events=1104 hash=9348d8bf796f1b64 events=1104 exit=1
rep2   exit=1   events=1104 hash=9348d8bf796f1b64 events=1104 exit=1
diff  rep1 vs rep2: MATCH events=1104 hash=9348d8bf796f1b64 exit_A=1 exit_B=1
```

Fired at `1100|1|pread64|fd=5 cnt=1 FAULT=disk_errno|-5`; the query fails cleanly and
deterministically: `IO Error: Could not read from file "yellow_tripdata_2019-01.parquet":
Input/output error` (exit 1; `--expect-exit 1` accepts it).

Clock surface: `now()` / `get_current_timestamp()` / `current_date` follow the virtual
clock (`2023-11-14 22:13:20.048+00` for seed 7, MATCH hash `af1b2955456d0013`). With
`wb seed new --seed 7 --clock-jump 5000@1` (plan `f4d74888fa43e3db`) the same query reports
`2023-11-14 22:13:25.048+00` and still MATCHes (hash `de9717ee2bcf419e`, events 322).

## 3. Simulator gaps found (each with a witness)

1. **AF_UNIX sockaddr padding is hashed (false divergence) — fixed upstream (`c578e21`).** glibc `getpwuid`
   opens `/var/run/nscd/socket` (AF_UNIX, `addrlen=110`) from a stack `sockaddr_un` whose
   bytes after the path are uninitialised. The tracer digested all 110 bytes, so two
   identical runs differed at `connect`: `A: addr=27ed8b6421a7e233` vs
   `B: addr=3b2f618e6f7b1d8b`, exit -2 both. `harness/src/detsim_ptrace.c` now hashes
   AF_UNIX sockaddrs only through the NUL terminator (`digest_sockaddr`, used by
   `connect`/`bind` and `sendto`); the same fix landed in `c578e21` (`digest_sockaddr` on
   `origin/main`).
2. **`clone3` return is not virtualised.** DuckDB 2.0.1 canonical runs diverge at
   `clone3|…|3852` vs `|3893`; the tracee-ordinal mapping covers `clone`, `gettid`,
   `getpid` but not `sys_clone3`.
3. **Thread counts and timed futexes.** DuckDB 2.0.1 spawns 39 background threads even
   after `SET threads=1` (`async_threads` default 32 + `threads` 8; the pools are created
   before the setting applies). Under `--sched` the query prints its result, then teardown
   deadlocks: the pool threads sit in `futex op=393` (`FUTEX_WAIT_BITSET|CLOCK_REALTIME`,
   a *timed* wait that returns `-ETIMEDOUT` on real Linux); the serial scheduler parks them
   as indefinite waiters, the main thread's `FUTEX_WAKE` never changes their word, and the
   run ends with `# seed-event sched.deadlock at=870` + exit 137. Trace hash
   `3941dec5cd5ff752` (deterministic) but the process is killed. DuckDB 1.1.3 with
   `SET threads=1` spawns 7 threads and completes (the results above) — the 2.0.1 gap is
   real: **timed futex waits are not modelled**, and the scheduler's `futex_would_block`
   should treat `FUTEX_WAIT_BITSET` with `FUTEX_CLOCK_REALTIME`/timeout as runnable after
   the virtual timeout.
4. **`random()` is not deterministic.** `wb run --seed 7 --sched -- duckdb -c "SET threads=1;
   SELECT random();"` DIVERGES on the stdout `write` (two different doubles). The tracer
   seeds `getrandom(2)` only; DuckDB's RNG is seeded from an unseeded source
   (`/dev/urandom` read / `std::random_device`). `now()` is fine.
5. **Host `/proc` and `/sys` reads leak into JVM-style traces** — not hit by the SQL runs
   (DuckDB's CLI does not read `/proc/stat`), but the same class as Kafka; DuckDB only
   reads `/proc/self/*` which is stable under the tracer's single-PID view.
6. **The Python test runner is multithreaded and flaky under `--sched`.** The ported
   runner uses `duckdb.connect(':memory:', config={'threads':1,'external_threads':1})`;
   with default threads only 3/22 sample tests MATCHed; with `threads=1` 10/22 MATCHed.
   Divergences sit at event ~1315-1375 (thread teardown interleaving: e.g. `A:
   rt_sigprocmask` vs `B: madvise` on tracee 15). One file that diverged in the sample
   (`test_collate_between.test`) MATCHed on a rerun (hash `150590c83d60205b`), so the
   serial scheduler is still not stable for this thread pattern.

Matched sample hashes (with `threads=1, external_threads=1`):
`string_agg_union` 1341 `448dd7607d243ce7`, `grouping_sets` 1364 `3c6cdf4bea616e7f`,
`test_macro_default_arg` 1350 `f91bb2e72bf258e1`, `create_as` 1346 `3051827fdd4550b7`,
`test_arithmetic_sqllogic` 1348 `a274f0340119bf4a`, `test_exists_union_by_name` 1351
`16f2236816750e91`, `duckdb_keywords` 1341 `bd26dd1760fa4fb3`, `date_limits` 1342
`ad58f33db7a2cceb`, `list_distinct` 1342 `9724c8875e89b90c`, `union_test` 1354
`64856e7b2ea13267`.

## 4. Upstream test suite

The upstream runner is `build/release/test/unittest` (C++, needs clang/g++ — cannot be
built under the FTLC-only rule, and FTLC refuses `-shared` so upstream helpers needing a
`.so` cannot be built either). The 2,557 `test/sql/**/*.test` SQLLogicTest files were
ported to a Python SQLLogicTest interpreter (`/home/boxd/apps/slt/slt.py`, supports
`statement ok/error`, `query`, `----` expected rows, `restart`, skips `require`,
`skipif/onlyif`, `loop/foreach`). Run natively against `duckdb==1.1.3`:

```
TOTAL {'pass': 963, 'fail': 741, 'skip': 853, 'err': 0} elapsed 198.9
```

Failure classes (741): 414 `result_mismatch` (runner formatting of nested types: maps
`{k=v}` vs `{k: v}`, lists with quotes, multi-value rows), 180 `query_fail` and 136
`stm_fail` (mostly tests needing extensions/unsupported test directives), 9
`expected_error`, 2 `unknown`. The skips are 853 files carrying `require …`/conditionals.

Wrap-under-world-balance measurement on a stride sample of 22 passing files:
**10 MATCH / 12 DIVERGED**, divergence class = gap 6 (thread teardown interleaving).

## 5. Post-fix re-measure on `origin/main` `105f9bc`

After pulling the tracer fixes (`c578e21` pids/urandom/proc/sockaddr/clone3, `99c1250`
serial scheduler) and rebuilding on egress-a:

| run | result on 105f9bc |
|---|---|
| DuckDB 1.1.3 analytic query (`--sched`, `SET threads=1`) | **MATCH** events=1685 hash=`01197b1c1deaa498` |
| DuckDB 1.1.3 file-backed create+query+checkpoint (`--fresh-cwd`) | **MATCH** events=2095 hash=`2ac3ca43841cea47` |
| DuckDB 1.1.3 EIO@1100 fault (`fault_eio.seed`) | **MATCH** events=1104 hash=`677e5357fe7dc8e9`, exit 1, `FAULT=disk_errno|-5` on `pread64 fd=5` |
| DuckDB 1.1.3 `now(), current_date` with `clock.jump 5000@1` | **MATCH** events=322 hash=`9895ccd5bc6bb71f` |
| DuckDB 2.0.1 same analytic query (`--sched`) | **MATCH** events=1228 hash=`5dd7e7db53bd254c` (was exit 137 / `sched.deadlock` on `8cf9925`) |
| DuckDB 1.1.3 `SELECT random()` | still **DIVERGED** on stdout digest (gap 4 open) |

So gaps 1, 2 and the 2.0.1 timed-futex deadlock (gap 3) are closed on `origin/main`;
`random()` seeding (gap 4) and the Python-runner thread-teardown flake (gap 6) remain.

## 6. `random()` root cause (2027-01-01, main `8d29ad3`)

The remaining DuckDB `SELECT random()` divergence is **not** a syscall entropy gap. It is
libstdc++'s `std::random_device("default")` selecting the **RDRAND/RDSEED instruction**
backend on this CPU (the libstdc++ `_M_init` code checks CPUID and sets a function pointer
to an `rdrand`/`rdseed` helper), which ptrace cannot intercept.

Witness: copying `/lib/x86_64-linux-gnu/libstdc++.so.6`, patching the three helper entries
to return a fixed value, and running with `LD_LIBRARY_PATH` makes the query **MATCH**
(331 events, hash `64b4088f0b3ae040`) while the unmodified system library still DIVERGES
(319 events). `ARCH_SET_CPUID` CPUID faulting (`syscall(158, 0x1012, 0)`) returns `ENODEV`
on this AMD EPYC host, so the tracer cannot mask the CPUID feature; a runtime code patch
of libstdc++ text was also tried and tested, but is version-specific and not kept as a
generic harness fix. Workarounds for deterministic SQL: use explicit `SELECT
setseed(...)`, or run under a CPU model without RDRAND/RDSEED (`-cpu ...,-rdrand,-rdseed`).

`AT_RANDOM` is now deterministic (`getauxval(AT_RANDOM)` direct probe MATCHes) after
`8d29ad3`; DuckDB's remaining gap is solely the libstdc++ RDRAND/RDSEED backend.

## Minimal gaps to go further

- A DuckDB test runner built with the official C++ `unittest` (blocked by FTLC-only rule).
- Serial scheduler: model timed futex waits (gap 3) and stabilise teardown order (gap 6).
- Seed read(/dev/urandom) or make DuckDB's RNG derive from `getrandom(2)` (gap 4).
- Virtualise `clone3` return values to tracee ordinals (gap 2).

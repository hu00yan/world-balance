# Real application pilot — PostgreSQL 17.12

Run 2027-01-01 on `detsim-box` (Debian 13, Linux 6.18.60 x86_64, 4 vCPU), `wb` built with
FTLC 0.4.22 from `main` `8cf9925`, `postgresql 17.12-0+deb13u1` from apt.

Goal: install PostgreSQL, run a small real workload under the ptrace lane (`initdb` +
`create table`/`insert`/index/`update`/`select`/`checkpoint` in **single-user mode**),
compare the same seed twice, then a disk-EIO fault and a crash. **Result: no same-seed
MATCH** — 1460 of 1474 events identical, 14 differing events from four concrete
simulator gaps (PID values, `/proc/meminfo`, kernel-assigned SysV shm id, `sockaddr_un`
padding). The workload is deterministic on disk and recovery is verified.

## Setup

```sh
sudo apt-get update && sudo apt-get install -y postgresql postgresql-client   # 17.12
export PATH=/usr/lib/postgresql/17/bin:$PATH
initdb -D ~/pgdata --no-locale --encoding=UTF8 -A trust       # rc=0
cp -a ~/pgdata ~/pgdata-pristine                              # cluster template
```

The workload (`docs/apps/scripts/postgres-workload.sql`):

```sql
create table t(id int primary key, v text);
insert into t select g, 'value-' || g from generate_series(1,200) g;
create index t_v on t(v);
update t set v = 'upd-' || id where id % 3 = 0;
select count(*), sum(id) from t;
checkpoint;
```

Single-user mode (`postgres --single -D <datadir> postgres < sql`) is the right fit for the
ptrace lane: one process, no postmaster/backend forks, real WAL + heap + fsync work.

## The command shape (and why)

`wb run` gives every repetition a fresh cwd but the cluster has to be a pristine copy for
each repetition, and the command must be **postgres itself** (no `bash -c 'exec ...'`
wrapper) so the tracer's vDSO patch is applied to the postgres image:

```sh
# before each repetition: reset the data dir *in place* (keep its directory inode, see gap 4)
sudo -n ipcrm -a 2>/dev/null
find /tmp/pgfix/rep1/pgdata -mindepth 1 -delete
cp -a /data/home/pgdata-pristine/. /tmp/pgfix/rep1/pgdata/

cd /tmp/pgfix && env -i PATH=/usr/lib/postgresql/17/bin:/usr/bin:/bin HOME=/data/home \
  ~/wb-wbapps/wb run --seed 7 --repeat 1 --trace-dir /tmp/pgfix -- \
  /usr/lib/postgresql/17/bin/postgres --single -D /tmp/pgfix/rep1/pgdata postgres \
  < /data/home/w.sql
```

Run that twice into `pg14a.trace` / `pg14b.trace` and compare:

```sh
~/wb-wbapps/wb diff /tmp/pg14a.trace /tmp/pg14b.trace
```

```text
rep1   exit=0   events=1474 hash=36276dfbcb097e77 events=1474 exit=0
rep1   exit=0   events=1474 hash=3c6328261b1bf8c9 events=1474 exit=0
DIVERGE event index 344 (A seq 344, B seq 344)
  A: 344|connect|fd=4 addrlen=110 addr=42839e57fd20ceda|-2
  B: 344|connect|fd=4 addrlen=110 addr=c0a5c24eca9c7df6|-2
MISMATCH divergent_events=14 events_A=1474 events_B=1474 hash_A=36276dfbcb097e77 hash_B=3c6328261b1bf8c9
```

### What was tried before this shape

| attempt | events | hashes | differing | why it failed |
|---|---|---|---|---|
| `wb run -- bash -c 'cp -a pgdata-pristine ./pgdata && exec postgres --single ...'` | 1422 | `d5f60b575c520e2e` / `06bdda2fee5942b7` | 38 | wrapper `bash` gets the vDSO patch, the postgres image after `exec` does not (`vdso_tried` stays set) → real wall-clock time leaks into logs/WAL; also real PIDs |
| same, inside `unshare -U -p -f --map-user=1000 --map-group=1000` (PID namespace, deterministic PIDs 1/2) | 1471 | `7b2d6d27333a4c9b` / `1c82a752b2618d67` | 35 | PIDs become deterministic, but the tracer reads `/proc/<pid>/auxv` with the namespaced pid against the host procfs → **vDSO patch fails**, 0 clock syscalls traced, logs show real 2027 wall-clock timestamps |
| direct `postgres` (no shell), no namespace — **final** | 1474 | `36276dfbcb097e77` / `3c6328261b1bf8c9` | 14 | vDSO patch works (128 clock syscalls traced, log lines stamped `2023-11-14 22:13:20.xxx` = virtual `1700000000`), PIDs are real |

## The 14 remaining differences (all root-caused)

`write` ×5, `read` ×3, `connect` ×1, `getppid` ×1, `shmget`/`shmat`/`shmctl` ×3,
`pwrite64` ×1:

1. **PID values are not virtualised outside `--sched`.** `getppid` returns the tracer's
   host pid (`206004` vs `206037`); the pid is written into `postmaster.pid` (`write fd=6
   cnt=49`, `pwrite64 cnt=69`) and into every server log line (`[210622] LOG: ...`). The
   tracer only *logs* `getpid`/`gettid`/`clone` returns as ordinals — the kernel value the
   program receives is real. Workaround tried (PID namespace) breaks the vDSO patch (table
   above), so both cannot hold with the current tracer.
2. **`/proc/meminfo` is read unfiltered.** PG reads it in `GetHugePageSize()`
   (`src/backend/port/sysv_shmem.c`), unconditionally (also with `huge_pages=off` and
   `shared_memory_type=mmap`). The read buffer digest changes with the host's `MemFree`;
   only the `Hugepagesize:` line is parsed, so the value has no semantic effect (`read
   fd=6 cnt=1024` + `cnt=479`).
3. **`connect` sockaddr digest covers uninitialised padding.** `addrlen=110` is the whole
   `sockaddr_un`; the digest hashes all 110 bytes, including stack bytes past the path's
   NUL (`addr=4283...` vs `c0a5...`) even though the path is identical.
4. **Kernel-assigned SysV shm id leaks.** `shmget` returns 46 vs 47 (IDR cyclic allocator
   does not reuse on IPC_RMID); `shmat`/`shmctl` carry it and it is written into
   `postmaster.pid` and logs. The *key* is deterministic (`0x5b62`) as long as the data
   directory's inode is stable — that is why the directory is reset in place above.

Progress from the first shape (38 diffs) to the final (14 diffs) came from: no shell
wrapper (time virtualised), `env -i` (stable argv/env stack layout), stable data-dir inode
(shm key fixed), `ipcrm -a` before each run.

## Fault-injected runs (final recipe)

### Disk EIO on the WAL write

```sh
cd ~/wb-wbapps && ./wb seed new --seed 7 --disk-errno EIO@922,count=1 --out ~/fault_pg2.seed
# seed=7  disk.errno at=922 count=1 errno=5 ops=15        hash f0e0e34a33ac5876
# (seq 922 is the first postmaster WAL pwrite64 fd=11, 163840 bytes)
# ... reset pgdata, then:
./wb run --seedfile ~/fault_pg2.seed --repeat 1 --expect-exit 134 --trace-dir /tmp/pgfix -- \
  postgres --single -D /tmp/pgfix/rep1/pgdata postgres < ~/w.sql
```

```text
rep1   exit=134 events=927  hash=baa5ad0302c7917b events=927 exit=134
RESULT: MATCH
923:# seed-event disk.errno at=922 errno=5 ops=15 seq=922
924:922|pwrite64|fd=11 cnt=163840 data=79ce722dbf4f6648 FAULT=disk_errno|-5
backend> 2023-11-14 22:13:20.020 UTC [210622] PANIC:  could not write to log file
 "000000010000000000000001" at offset 5447680, length 163840: Input/output error
```

PostgreSQL PANICs on the injected EIO and aborts (exit 134), with the virtual clock
reading (`2023-11-14 22:13:20`).

### Crash (`proc.kill` SIGKILL) and recovery

```sh
./wb seed new --seed 7 --proc-kill 1100 --out ~/kill_pg2.seed
# seed=7  proc.kill at=1100 actor=0 count=1 signal=9      hash 33a020b4b914472f
./wb run --seedfile ~/kill_pg2.seed --repeat 1 --expect-exit 137 --trace-dir /tmp/pgfix -- ...
```

```text
rep1   exit=137 events=1099 hash=f6d4432c5c185927 events=1099 exit=137
RESULT: MATCH
1101:# seed-event proc.kill at=1100 actor=0 count=1 signal=9 seq=1100
```

Restarting postgres on the crashed data dir performs WAL crash recovery:

```text
LOG:  database system was interrupted; last known up at 2023-11-14 22:13:20 UTC
LOG:  database system was not properly shut down; automatic recovery in progress
LOG:  redo starts at 0/1532B60
LOG:  redo done at 0/1566F30
```

## Simulator gaps (one line each)

| gap | surface | evidence |
|---|---|---|
| PID values not virtualised (non-serial lane); PID namespace + vDSO patch are mutually exclusive (tracer resolves `/proc/<pid>/auxv` with namespaced pids) | `getpid`/`getppid`/`clone` values, log prefix, lock files | 5 `write` + 1 `getppid` + 1 `pwrite64` diffs; namespace table above |
| `/proc/meminfo` read content is host state and enters the trace digest | `read` of host `/proc` files | 2 `read` diffs (1024 + 479 bytes) |
| `connect`/`bind` sockaddr digest hashes full `addrlen` incl. uninitialised padding | `AF_UNIX` `sockaddr_un` | 1 `connect` diff |
| SysV shm id is kernel-assigned and monotonic across runs; leaks into lock files/logs | `shmget`/`shmat`/`shmctl` | 3 syscall diffs + `postmaster.pid` rewrite |
| (not fixed here) `connect` to a unix socket tries are recorded per attempt; harmless but noisy | | |

## Reproduce from scratch

```sh
sudo apt-get install -y postgresql postgresql-client
/usr/lib/postgresql/17/bin/initdb -D ~/pgdata --no-locale --encoding=UTF8 -A trust
cp -a ~/pgdata ~/pgdata-pristine
mkdir -p /tmp/pgfix/rep1/pgdata
# copy docs/apps/scripts/postgres-workload.sql to ~/w.sql
# then the per-run reset + wb run command from "The command shape (and why)" twice,
# and `wb diff pg14a.trace pg14b.trace`.
```

## Post-fix re-test (2027-01-01, tracer fixes)

After normalizing pointer returns, PID/gettid/getppid returns, `/proc/meminfo` read digests,
AF_UNIX sockaddr padding, and SysV shm ids, the exact two-run recipe above was re-run on
`detsim-box` (same `pgdata-pristine`, `ipcrm -a`, seed 7, repeat 1) and both runs gave the
same trace: **1474 events, hash `d279fc8b1b44b355`, `wb diff` MATCH**. The gap table above is
closed; PID namespace is no longer needed because getpid/getppid/gettid are virtualized in the
ptrace lane.

---

## Production-grade deployment (Debian package, primary + streaming standby)

Beyond the single-user pilot, the packaged PostgreSQL 17.12 service was used in its normal
cluster form on detsim-box (`pg_lsclusters` → `17 main 5432 online postgres
/var/lib/postgresql/17/main`, systemd-managed, `wal_level=replica`, `max_wal_senders=10`,
`listen_addresses=localhost`).

```sh
sudo -u postgres psql -c "create role replicator with replication login password 'rep';" \
  -c "create role app login password 'app';" -c "create database appdb owner app;"
sudo -u postgres env PGPASSWORD=rep pg_basebackup -h 127.0.0.1 -U replicator \
  -D /var/lib/postgresql/17/standby -R -X stream -P
# base backup completed (standby.signal + primary_conninfo written by -R)
sudo -u postgres pg_ctl -D /var/lib/postgresql/17/standby -o "-p 5433" -l /tmp/standby.log start
# pg_stat_replication on the primary: state=streaming, walreceiver on 127.0.0.1:43798
```

Workload on the primary (`psql "host=127.0.0.1 port=5432 user=app dbname=appdb"`): `orders`
table with 20000 rows, an index, an update of 2880 rows, a `create table ... as select`:

```text
CREATE INDEX / UPDATE 2880 / count=20000 sum=1002780.00 / SELECT 200
```

Read-only standby check:

```sh
psql -h 127.0.0.1 -p 5433 -U app -d appdb -Atc "select count(*), sum(amount) from orders;"
# 20000|1002780.00
```

The multi-process postmaster/backend/replication shape is not exercised by the ptrace lane:
its children are untraced and the tracer's `waitpid(-1)`/follow interaction already breaks
`initdb` (below).

## Upstream test suite — PostgreSQL core regression (`pg_regress`)

Debian ships `pg_regress` (`/usr/lib/postgresql/17/lib/pgxs/src/test/regress/pg_regress`);
the test SQL/expected files come from `apt-get source postgresql-17` (17.12).

```sh
cd ~/src/postgresql-17-17.12/src/test/regress
/usr/lib/postgresql/17/lib/pgxs/src/test/regress/pg_regress \
  --bindir=/usr/lib/postgresql/17/bin --inputdir=. --outputdir=/tmp/pgreg \
  --dlpath=/usr/lib/postgresql/17/lib --max-concurrent-tests=20 \
  --temp-instance=/tmp/pgreg/inst --no-locale --encoding=UTF8 --schedule=parallel_schedule
```

```text
1..229
# 21 of 229 tests failed.
```

**208 / 229 pass; 21 fail — every one of the 21 is the missing regression helper shared
library `/usr/lib/postgresql/17/lib/regress.so`** (the `sql/` inputs run fine; the failures
are `could not access file ".../regress.so": No such file or directory` and the functions
it provides):

| test | first error |
|---|---|
| test_setup | `could not access file ".../regress.so"` |
| encoding, create_function_c, create_type, create_view, triggers, lock, alter_generic, misc, misc_functions, foreign_data, indirect_toast, conversion, attribute_version, compression_pglz | `could not access file ".../regress.so"` |
| opr_sanity | `function binary_coercible(oid, oid) does not exist` |
| select_views | `relation "iexit" does not exist` |
| copy2 | `type "widget" does not exist` |
| alter_table | `function ttdummy() does not exist` |
| rowtypes | `function expanded_record_info(expanded_comp) does not exist` |
| rowtypes_alter | `function expanded_record_field_text(rta_type, integer) does not exist` |

Minimal gap: `src/test/regress/regress.c` has to be compiled to a shared library and put in
the server's `lib` directory; Debian's binary packages do not ship it, and **FTLC cannot
build shared libraries** (`ftlc: error: '-shared': FTLC does not support shared libraries`).
This is an upstream-suite packaging/compiler gap, not a world-balance determinism finding.

## Upstream suite under world-balance (attempts, concrete gaps)

1. **`initdb` under `wb run` fails** (blocks any suite driver that initialises a cluster
   inside the traced tree):

   ```sh
   ~/wb-wbapps/wb run --seed 7 --repeat 1 -- \
     /usr/lib/postgresql/17/bin/initdb -D /tmp/idbt/data --no-locale --encoding=UTF8 -A trust
   ```

   ```text
   rep1   exit=1   events=32478 hash=0bff037f858a63d3
   2023-11-14 22:13:20.239 UTC [53] HINT:  Is another postgres (PID 42) running in data directory "/tmp/idbt/data"?
   pclose() failed: No child processes
   initdb: removing data directory "/tmp/idbt/data"
   ```

   Trace: `initdb` spawns `sh` (tracee 2) → `vfork` → `postgres --boot` (tracee 3), then
   `wait4 a0=4 ...|-10` (ECHILD) — the parent's wait on its popen child fails. Gap: the
   ptrace lane follows children (`vfork`/`clone3` become tracees) and the traced parent's
   `wait4` on them returns `ECHILD`; no app-level test can run a forking helper under it.

2. **`pg_regress` driven under `wb run`** (2-test schedule `boolean`, `int4`):
   `wb run --seed 7 --repeat 2 -- pg_regress ... --schedule=/tmp/wb_schedule` →
   `rep1 exit=2 events=52558 hash=fd83d5626ad1d0fa`, `rep2 exit=2 events=53327
   hash=3aed16e41b5378a3`, `DIVERGE event index 207 ... newfstatat ... -2 vs 0`,
   `MISMATCH divergent_events=48690`. pg_regress then bails with `# initdb failed`
   (same `pclose() failed: No child processes` above). The trace also diverges massively
   because the test driver's untraced children (initdb, postmaster, psql) run on the real
   clock and their completion order leaks into the parent's syscalls.

### Post-fix verification by the wb-apps thread (`d9c0abc`, rebuilt on detsim-box)

- The two-run single-user recipe above (same `pgdata-pristine`, `ipcrm -a`, seed 7,
  `--repeat 1`) now gives **`MATCH events=1474 hash=2ba3456a09ae3be1`** (both runs exit 0).
- `initdb` under `wb run` still fails on the post-fix tracer, with a different error:
  `FATAL: could not create directory "base/1": No such file or directory` /
  `PANIC: cannot abort transaction 1, it was already committed` (exit 1, 43856 events,
  hash `9b377ce6e1fb2d4d`), so the pg_regress suite still cannot initialise a cluster
  inside the traced tree.

## Round 2 re-verification (main `105f9bc`, 2027-01-01, detsim-box)

Rebuilt `wb` on detsim-box with FTLC 0.4.22 from `105f9bc`; same pristine data dir,
in-place reset and `ipcrm -a` recipe as above:

- Two separate `wb run --seed 7 --repeat 1` invocations: **both exit 0, 1474 events,
  hash `dd64568b7587e7bf`; `wb diff` MATCH**. (The earlier post-fix hash changed with
  the scheduler/arg-normalisation commits in `99c1250`.)
- **`initdb` now succeeds under wb** (previously failed with `pclose() failed: No
  child processes`, then with `could not create directory base/1`):
  `wb run --seed 7 --repeat 1 -- initdb -D /tmp/idbt/data --no-locale --encoding=UTF8 -A trust`
  → exit 0, 68310 events, hash `e08d4e58ee2da6a9`. The `wait4`/`waitid` PID
  translation in `99c1250` closes the initdb gap.
- `pg_regress` under wb was not re-run in round 2 (it was blocked only by `initdb`;
  a multi-process pg_regress run is the next follow-up).

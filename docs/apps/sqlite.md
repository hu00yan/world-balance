# Real application pilot — SQLite 3.55.0

Run 2027-01-01 on `egress-b` (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU), `wb`
built from `main` `8cf9925` with FTLC 0.5.11 (`~/ftlc-x64-linux`), SQLite 3.55.0
amalgamation (`sqlite-amalgamation-3550000.zip`) built with FTLC.

Goal: build SQLite and a real write+fsync workload (rollback journal, `PRAGMA
synchronous=FULL`, 5 `BEGIN;INSERT;COMMIT;` transactions, invariant oracle linked), run it
under the ptrace lane, same seed twice → MATCH, then inject a disk EIO on the journal
fsync. **Result: MATCH on the ptrace lane** (535 events, hash `0926d7c28bf570ee`) once two
concrete simulator gaps are worked around; the stock build diverges on a third-party
`/dev/urandom` read and on the per-repetition cwd basename.

## Build (FTLC only)

```sh
curl -sO https://sqlite.org/2026/sqlite-amalgamation-3550000.zip && unzip -q sqlite-amalgamation-3550000.zip
~/ftlc-x64-linux -std=gnu11 -O2 -DSQLITE_OMIT_RANDOMNESS -c sqlite-amalgamation-3550000/sqlite3.c -o sqlite3.o
~/ftlc-x64-linux -std=gnu++23 -O2 -Isqlite-amalgamation-3550000 \
  -o sqlite_wl wl.cpp inv.cpp sqlite3.o -ldl -lpthread -lm
# a shell-only build (no workaround flags) for the stock comparison:
~/ftlc-x64-linux -std=gnu11 -O2 -o sqlite3-ftlc shell.c sqlite3.c -ldl -lpthread -lm
```

`wl.cpp` is the workload: it pre-creates and unlinks `test.db` (so two repetitions in one
cwd start from the same state), opens the DB with `sqlite3_open`, sets
`journal_mode=DELETE` and `synchronous=FULL`, then runs 5 transactions each consisting of
one `INSERT` + `COMMIT` (the commit path writes the 512-byte journal header, fsyncs the
journal, opens+fsyncs the working directory, copies the 4096-byte page into the DB,
fsyncs the DB, unlinks the journal). Each commit is wrapped in
`inv_op_begin("commit")`/`inv_op_end(rc)`; a successful commit calls `inv_fsync_done(0)`
with a read-only reopen of `test.db` as `durable_sig`. It prints
`WL_DONE commits=N rows=N sig=<fnv>` and `INVSTAT ...`.

## Clean run — same seed twice → MATCH

`wb run --repeat 2` puts the two repetitions in `rep1`/`rep2` directories. SQLite opens
the working directory itself (`openat(".")`, to fsync it), so the shared `--cwd` is used
for both repetitions; the workload resets `test.db` at start.

```sh
cd ~/ks-apps/sqlite-wl/cw && rm -f test.db*
$HOME/ks-apps/wb-src/wb run --seed 7 --repeat 2 --cwd $PWD -- ../sqlite_wl
```

```text
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /home/boxd/ks-apps/sqlite-wl/cw/.wb/runs/run-20270101-080855-Ear1nW
rep1   exit=0   events=535  hash=0926d7c28bf570ee events=535 exit=0
rep2   exit=0   events=535  hash=0926d7c28bf570ee events=535 exit=0
diff  rep1 vs rep2: MATCH events=535 hash=0926d7c28bf570ee exit_A=0 exit_B=0
RESULT: MATCH
```

Workload output (from `rep1.out`):

```text
WL_DONE commits=5 rows=5 sig=99b6c8f6
INVSTAT checks atomicity=0 durability=5 recovery_consistency=0 monotonicity=5 idempotence=0 fires atomicity=0 durability=0 recovery_consistency=0 monotonicity=0 idempotence=0
```

Seed 8 gives the same 535-event trace (`0926d7c28bf570ee`): the workload never reads a
seeded source, so it is seed-invariant as DET-2 allows.

## Fault injection — `disk.errno` EIO on the commit's journal fsync

`fsync` calls sit at seq 55/57/60/63 (commit 1), 93/95/98/101 (commit 2), …; `at=93` is
the journal fsync of the second commit.

```sh
$HOME/ks-apps/wb-src/wb seed new --seed 1 --disk-errno EIO@93,count=1 --out $PWD/fault.seed
# /home/boxd/ks-apps/sqlite-wl/cw/fault.seed hash=add57a46368fda91
# disk.errno at=93 errno=EIO ops=write,fsync,open,read count=1

$HOME/ks-apps/wb-src/wb run --seedfile fault.seed --repeat 2 --cwd $PWD --expect-exit 0 -- ../sqlite_wl
```

```text
seed   1  plan=add57a46368fda91  events=1
rep1   exit=0   events=509  hash=169e7a18b7bce433 events=509 exit=0
rep2   exit=0   events=509  hash=169e7a18b7bce433 events=509 exit=0
diff  rep1 vs rep2: MATCH events=509 hash=169e7a18b7bce433 exit_A=0 exit_B=0
RESULT: MATCH
```

`rep1.out`:

```text
sqlite rc=10 msg=disk I/O error
sqlite rc=1 msg=cannot rollback - no transaction is active
commit 1 failed
WL_DONE commits=4 rows=4 sig=28482979
INVSTAT checks atomicity=1 durability=4 recovery_consistency=0 monotonicity=5 idempotence=0 fires atomicity=0 durability=0 recovery_consistency=0 monotonicity=0 idempotence=0
```

Trace witness:

```text
94:# seed-event disk.errno at=93 errno=5 ops=15 seq=93
95:93|fsync|fd=5 FAULT=disk_errno|-5
```

SQLite's `COMMIT` fails with `SQLITE_IOERR` (rc=10), the failed transaction leaves the DB
at 4 rows (atomicity checked, no violation), and the fault run is itself deterministic
(same `169e7a18b7bce433`).

Oracle contract (lightweight assertions over the linked oracle):

```sh
$HOME/ks-apps/wb-src/wb oracle --bin ../sqlite_wl --seedfile $PWD/fault.seed \
  --forbid atomicity --forbid durability --print-output
# exit 0, INVSTAT ... fires none, RESULT: PASS — no forbidden invariant fired
```

## What did not work (simulator gaps)

| # | gap | evidence | workaround used |
|---|---|---|---|
| 1 | **Reads of `/dev/urandom` are unseeded.** SQLite's `unixRandomness` opens `/dev/urandom` and reads 44 bytes for the rollback-journal header nonce; the ptrace lane seeds `getrandom(2)` only. | stock build, seed 7 (`sqlite3-ftlc test.db "…5 COMMITs…"`): rep1 `50dfb63652d60899` vs rep2 `b3606123a8776813`; first diff event 68 `read\|fd=6 cnt=44 data=37ed7450c01916a8` vs `e95ef62c9a1e1af8`, preceded by `67\|openat\|dirfd=-100 path=urandom flags=524288\|6` | compile SQLite with `-DSQLITE_OMIT_RANDOMNESS` (its own testing switch: zeroes the nonce); the workload is otherwise the stock journal+fsync path |
| 2 | **The per-repetition cwd basename leaks into the trace.** SQLite fsyncs the directory by `openat(AT_FDCWD, ".", O_RDONLY)`; the tracer resolves `.` to the tracee cwd and normalises to the basename, which is `rep1` vs `rep2` under `wb run --repeat 2`. | default per-rep cwd, `SQLITE_OMIT_RANDOMNESS` build: rep1 `760a5544e1fe83ea` vs rep2 `a6031120e75e6380`; first diff event 72 `openat\|dirfd=-100 path=rep1 flags=524288\|6` vs `path=rep2 ...`; only 4 divergent events | run both reps in one fixed `--cwd` (`wb run --cwd $PWD`) and let the workload reset `test.db` in place |
| 3 | **`unlink` of a file that may or may not exist** is a real trace input (return `-2` vs `0`) if a workload does not pre-create state; no tracer involvement, workload-side | observed while shaping the shared `--cwd` run | workload pre-creates `test.db` (open+close) so its unlink return is `0` in both reps |
| 4 | (n/a) SQLite is single-threaded here; no `clone`/`futex`/socket surfaces exercised. WAL mode and shared-cache would add `/dev/shm` + malformed IPC names and `mmap` addresses. | — | not attempted |

Gaps 1 and 2 are tracer-side: seeding `/dev/urandom` reads (map the opened path to the
seeded RNG stream) and normalising a tracee's own cwd (`.`/cwd basename → a fixed token)
would let the stock SQLite build match with default `--repeat`.

## Production-grade deployment

- **Standard release**: official SQLite 3.55.0 (2026-12-07) amalgamation, built with FTLC
  from source (`sqlite3.h`/`sqlite3.c`/`shell.c`), installed as `sqlite3-ftlc`; the host
  also carries the Ubuntu 24.04 distro package `sqlite3 3.45.1`.
- **Real configuration**: rollback journal (`journal_mode=DELETE`), `synchronous=FULL`
  (fsync of journal, directory and DB page on every commit), `page_size=4096` default,
  one connection, no WAL. The workload is the standard `sqlite3_open`/`BEGIN`/`INSERT`/
  `COMMIT` path (no shims other than `SQLITE_OMIT_RANDOMNESS`, which only zeroes the
  journal nonce).

## Upstream test suite (SQLite Tcl tests under world-balance)

SQLite's own regression suite is Tcl: `sqlite-src-3550000.zip` → `./configure
--disable-shared && make -j8 testfixture` (Tcl 8.6 + `tcl-dev`; this is SQLite's upstream
harness, built with the system toolchain `gcc`/`make` as upstream's Makefile expects, not
our code) → `testfixture`. Each file runs dozens to hundreds of tests in one process.

Standalone baseline (`./testfixture test/<name>.test`), all `0 errors out of N tests`:

| file | tests | under wb: run result | under wb: same-seed trace |
|---|---|---|---|
| insert.test | 84 | exit 0, 0 errors | DIVERGED at 4052 (tracee-2 `execve hostname` vs tracee-1 `read`) |
| select1.test | 199 | exit 0, 0 errors | DIVERGED at 5568 |
| where.test | 323 | exit 0, 0 errors | DIVERGED at 11324 |
| index.test | 121 | exit 0, 0 errors | DIVERGED at 15154 |
| join.test | 200 | exit 0, 0 errors | DIVERGED at 10071 |
| delete.test | 68 | exit 0, 0 errors | **MATCH** (`1eaf2c7c7fd8e7bf`, 8185 events) |
| update.test | 142 | exit 0, 0 errors | DIVERGED at 6961 |
| attach.test | 113 | exit 0, 0 errors | DIVERGED at 235 (`newfstatat …\|0` vs `\|-2`, file left by previous rep in shared cwd) |
| vacuum2.test | 38 | exit 0, 0 errors | DIVERGED at 2514 |
| wal.test | 581 | exit 0, 0 errors | DIVERGED at 905 (214116 vs 214135 events) |
| autoinc.test | 88 | exit 0, 0 errors | DIVERGED at 6821 |
| count1.test | — | exit 1 (Tcl harness error, fails standalone too) | n/a |

**Result: 1,957 upstream tests executed across 11 files with 0 test failures**, all under
`wb run --seed 7 --repeat 2`; 1 of 11 files produced an identical same-seed trace
(`delete.test`), 10 diverged. The failures in the *trace* are simulator gaps, not SQLite
failures:

1. **multiprocess/thread interleaving is not deterministic without `--sched`**. The tail
   of each test file runs `testfixture`'s own child process / thread work; divergence
   indices sit at the very end (e.g. 4052 of 4122) or expose a second tracee
   (`4051|2|execve|path=hostname` vs `4053|1|read|fd=7`). `wb run --sched` on
   `test/insert.test` did not complete within 110 s (serial scheduler stalls on the
   testfixture process mix).
2. **shared `--cwd` carries file state between repetitions** (`attach.test`:
   `newfstatat` returns 0 in rep1 and -2 in rep2 because a temp file from the previous
   repetition exists). With per-rep cwds the cwd basename would leak instead (gap 2 above).
3. **`/dev/urandom`/`random()` paths inside tests** are unseeded (gap 1), same as the
   stock shell build.
4. `wal.test` adds SQLite's WAL layer (shared-memory `-shm` files, salts, `mmap`) and its
   event count differs between reps (214116 vs 214135) — a combination of (1)–(3).

Not attempted: the full `make test` / `veryquick` run (tens of thousands of tests, hours
under the 42 µs/syscall ptrace lane and it needs a writable tree plus a networked Tcl
harness); the table above is the time-boxed sample.


## Upstream Tcl suite under the simulator (2027-01-02, egress-a, FTLC 0.4.22, main `48e4c7f`)

Built the upstream SQLite 3.45.1 Tcl test harness (`sqlite-src-3450100.zip`,
`./configure && make testfixture`, tcl8.6-dev). Native:

```sh
cd /tmp/sqlite-src-3450100 && ./testfixture test/delete.test
# 0 errors out of 68 tests on egress-a Linux 64-bit little-endian    (0.06 s)
```

Under wb (serial scheduler, both reps):

```sh
cd ~/wb-a
./wb run --seed 7 --repeat 2 --cwd /tmp/sqlite-src-3450100 --sched -- \
  ./testfixture test/delete.test
# rep1   exit=0   events=8152 hash=1aaa1d2ca86ec5b9
# rep2   exit=0   events=8152 hash=1aaa1d2ca86ec5b9
# RESULT: MATCH
```

`rep1.out` starts `delete-1.1... Ok`, `delete-2.1... Ok`, ... and ends with
`0 errors out of 68 tests`.

Fault injection arm (`disk.errno` EIO at event 400, the first pwrite64 is refused):

```sh
./wb seed new --seed 7 --disk-errno EIO@400,count=1 --out /tmp/sq-fault.seed
# hash=cf40b6267a719425
./wb run --seedfile /tmp/sq-fault.seed --repeat 2 --cwd /tmp/sqlite-src-3450100 \
  --sched -- ./testfixture test/delete.test
# rep1   exit=1   events=8155 hash=19898772fb716c8d
# rep2   exit=1   events=8155 hash=19898772fb716c8d
# diff  rep1 vs rep2: MATCH events=8155 hash=19898772fb716c8d exit_A=1 exit_B=1
```

Witness `400|1|pwrite64|fd=5 cnt=4 data=4d25757f9dce1242 FAULT=disk_errno|-5`, and the
rep1 output reads `Error: disk I/O error` / `5 errors out of 68 tests` — the fault arm is
deterministic across reps and the suite reacts to it.

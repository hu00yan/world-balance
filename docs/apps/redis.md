# Redis under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
`redis-server 7.0.15`, `redis-cli 7.0.15`, `redis-check-rdb`, `redis-check-aof` (apt).
World-balance `main` `105f9bc` (re-verified; originally `99c1250`) (real-app tracer fixes from the sibling pilot + the
deterministic serial scheduler rewrite, `wait4`/`waitid` PID translation,
`/proc/*/stat` normalization and per-syscall argument-count digests; see
`docs/apps/nginx.md` §5). `egress-a` was reached for the generic `waitpid` and `unshare`
checks; the Redis tools and serving runs ran on egress-b.

## 1. Install and workload driver

```sh
sudo apt-get install -y redis-server      # 7.0.15
```

Driver: [`apps/redis/redis_driver.c`](../../apps/redis/redis_driver.c). Writes
`redis.conf` in the fresh cwd and forks `/usr/bin/redis-server redis.conf`:

```
port <port>
bind 127.0.0.1
daemonize no
dir ./data
dbfilename dump.rdb
appendonly yes
appendfilename appendonly.aof
appendfsync always
save ""
logfile ""
loglevel warning
pidfile logs/redis.pid
```

then sends inline RESP: `SET alpha/beta/gamma`, `INCR counter` ×2, `LPUSH mylist a b c`,
`SAVE` (RDB), `SET delta`, `GET alpha`, `SHUTDOWN NOSAVE`.

Native smoke (`unshare` PID namespace only to pin the PID natively):

```sh
~/ftlc-x64-linux -std=gnu++23 -O2 -o redis_driver redis_driver.c
rm -rf /tmp/rtest && mkdir /tmp/rtest && cd /tmp/rtest
unshare -rpf --mount-proc ~/wb-apps/redis_driver 16379
# CMD 0..8 replies +OK/+OK/+OK/:1/:2/:3/+OK/+OK/$3 ; redis_replies=9 exit=0
# data/dump.rdb (166 B) + data/appendonlydir/{appendonly.aof.1.base.rdb,
# appendonly.aof.1.incr.aof, appendonly.aof.manifest}
```

## 2. Redis under wb

### 2.1 Deterministic single-process Redis tools — MATCH

```sh
cd ~/wb-apps/world-balance
./wb run --seed 7 --cwd /tmp/rtest/data -- /usr/bin/redis-check-rdb dump.rdb
#   rep1/rep2 exit=0 events=291 hash=13a82c4e48f670d2   RESULT: MATCH
./wb run --seed 7 --cwd /tmp/rtest/data -- \
  /usr/bin/redis-check-aof appendonlydir/appendonly.aof.1.incr.aof
#   rep1/rep2 exit=0 events=303 hash=053a88ab8afd7b5b   RESULT: MATCH
```

(Both used to diverge on a 4096-byte `/dev/urandom` read — fixed by the urandom seeding
in `cf1818d`.)

### 2.2 Serving workload (writes, RDB, AOF) — MATCH

```sh
# two-actor scheduler seed: actor 2 for ticks 1..500, then alternating 1/2 through 2000
# (the driver stays ready in its connect-retry loop; actor 1 is the driver, actor 2 the
# forked redis-server)
./wb run --seedfile ~/wb-apps/redis_sched_v2.seed --fresh-cwd --sched -- \
  ~/wb-apps/redis_driver 16393
#   rep1 exit=0 events=756 hash=56b94292656ae1cd
#   rep2 exit=0 events=756 hash=56b94292656ae1cd
#   RESULT: MATCH
```

The driver output is complete: `CMD 0..8` replies (`+OK/+OK/+OK/:1/:2/:3/+OK/+OK/$3`) and
`redis_replies=9 exit=0`; RDB/AOF files are created in each rep cwd. The two-process
serving workload used to time out at ~9k events because the driver burned all 300
connect retries while redis was starved; the deterministic two-actor plan plus the serial
scheduler rewrite makes it finish in ~7 s. A separate divergence at event 427
(`read fd=9` on `/proc/self/stat`) was fixed by normalizing `/proc/*/stat` reads.

The `unshare -rpf` wrapper variant gave `RESULT: MATCH 276bc14b2fe0a768` (1345 events,
exit 1) on `cf1818d`, but the output showed `unshare: waitpid failed: No child processes`
and `CONNECT_FAIL` — redis never started. That path is now fixed generally by
`wait4`/`waitid` PID translation in `99c1250` (`unshare -rpf --mount-proc /bin/true`
MATCHes 155 events); the serving run above is still the direct driver route.

### 2.3 Fault-injection attempt

Not completed for this workload. The seed grammar itself is covered by
`harness/tests/sanity.sh` (25/25 passing) and the nginx fault run.

## 3. Upstream test suite (redis 7.0.15 `runtest`)

```sh
cd /tmp && curl -sS -o redis-7.0.15.tar.gz https://download.redis.io/releases/redis-7.0.15.tar.gz
tar xzf redis-7.0.15.tar.gz && cd redis-7.0.15
mkdir -p src
for b in redis-server redis-cli redis-check-rdb redis-check-aof redis-benchmark; do
  ln -sf /usr/bin/$b src/$b; done
```

Targeted suites — all green:

```sh
./runtest --single unit/type/string --single unit/dump --single unit/expire --single unit/multi
#   All tests passed without errors   (5 s / 22 s / 16 s / 6 s)
./runtest --single integration/aof --single integration/rdb
#   All tests passed without errors   (10 s / 6 s)
```

Full suite `./runtest --clients 1` was still running at the end of the session:
**1252 `[ok]`, 0 `[err]`** at the last sample (earlier `--clients 4` hit
`I/O error reading reply` in the diskless-replication tests on a box shared with other
Redis instances).

Running the Tcl suite under wb was not attempted to completion: the harness forks a
redis-server per test, uses `/dev/urandom` for `expr rand()` and real wall-clock sleeps,
which the current serial scheduler cannot drive.

## 4. Simulator gaps found (Redis view)

1. **PID in output/pidfile** — `logs/redis.pid` gets the PID; fixed by `cf1818d` PID
   virtualization for the ptrace lane.
2. **`/dev/urandom` seeding** — was unseeded, broke `redis-check-rdb` /
   `redis-check-aof`; fixed in `cf1818d`.
3. **Per-tracee seq numbering** — needed the `ps->seq` fix (this thread).
4. **Two-process serving workload under `--sched` didn't finish** — fixed in `99c1250`:
   deterministic two-actor scheduler plan, wait only on the selected pid, and
   parked-stop polling; full SET/SAVE/AOF/SHUTDOWN run matches in 756 events.
5. **`unshare` inside the trace breaks on PID virtualization** — fixed by `wait4`/`waitid`
   PID translation in `99c1250` (see nginx §5.8).
6. **Temp file names with PIDs** (`temp-<pid>.rdb` during `BGSAVE`, not exercised) rely
   on PID virtualization; the observed `temp-appendonly.aof.manifest` path is static.
7. **Teardown via `SHUTDOWN NOSAVE`** — fixed by the serial scheduler rewrite; both driver
   and server now exit `0` and the trace closes cleanly.
8. **`/proc/self/stat` reads leak real PID/start-time digits** — fixed in `99c1250`
   (`data=proc` for `/proc/*/stat`).

## Round 2 re-verification (main `105f9bc`, 2027-01-01)

Rebuilt `wb` on egress-b with FTLC 0.5.11 from `105f9bc`. Re-run:

| run | result | hash |
|---|---|---|
| `redis-check-rdb dump.rdb` | **MATCH** events=291 | `db4b21bce69605a0` |
| `redis-check-aof …incr.aof` | **MATCH** events=303 | `5cc61a32d4c9ebf9` |
| serving driver, `--seedfile redis_sched_v2.seed --sched` | **MATCH** events=756 | `e2d2f90854dd21a4` |

Driver output complete (9 replies, exit 0) and both reps match. Same gaps as §4
(upstream Tcl suite not driven under wb).


## Upstream `runtest` under the simulator (2027-01-02, egress-a, FTLC 0.4.22, main `48e4c7f`)

Source: `redis/redis` tag 7.0.15 built natively (`make -j8`, gcc as the app under test's
own build system). Native baseline:

```sh
cd /tmp/redis-src && ./runtest --single unit/type/string --clients 1
# Execution time of different units: 7 seconds - unit/type/string
# All tests passed without errors!
```

Under wb (before `de19871`): the Tcl client died immediately at the first `exec cat` with
`waiting for process to exit: child process lost (is SIGCHLD ignored or trapped?)` —
`wait4` returned ECHILD on a vforked child already reaped by the tracer (1,526 events,
both reps MATCH `2a61a850cc83e1c6`, exit 1).

After `de19871` (synthetic wait status): the suite gets past Tcl `exec` and starts the
redis server and test client, but rep1 stalls after 8,576 events with the redis event loop
spinning in `epoll_wait` (serial scheduler never wakes the blocked tracee); a 200 s timeout
killed the run before rep1 finished. Command:

```sh
./wb run --seed 7 --repeat 2 --cwd /tmp/redis-src --sched -- ./runtest \
  --single unit/type/string --clients 1
```

So the remaining blocker for redis's suite is the serial-scheduler/epoll-park gap
(same class as memcached).

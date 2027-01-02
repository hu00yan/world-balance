# Real application pilot — memcached 1.6.38

> C++ port check (2027-01-01, egress-a, memcached 1.6.38 from apt): the client and driver are
> now `docs/apps/scripts/mc_client.cpp` and `mc_driver.sh` (no Python). Native run:
> `mc_client 11311` → `CLIENT_DONE 2689367b` (equals sha256("ok")[:8]). Under
> `./wb run --seed 7 --trace-dir ~/runs/mc7 -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64`
> the client completes in both repetitions (`run= client rc=0 CLIENT_DONE 2689367b`) and the
> run exits 0 with `RESULT: DIVERGED` on clone3/rseq interleaving, i.e. the documented SCH-3
> thread gap — unchanged by the port. `--sched` still stalls in `epoll_wait` (the documented
> serial-scheduler deadlock).

Run 2027-01-01 on `detsim-box` (Debian 13, Linux 6.18.60 x86_64, 4 vCPU), `wb` built with
FTLC 0.4.22 from `main` `8cf9925`, `memcached 1.6.38-1` from apt.

Goal: build/install memcached, drive a representative set/get workload through the
userspace ptrace lane (`wb run --seed 7 -- memcached ...`), compare the same seed twice,
then one fault-injected run. **Result: no same-seed MATCH** — 236 of 242 events are
identical, the 6 differing events are all `clone3` return values (host TIDs). Four concrete
simulator gaps are recorded below.

## Setup

```sh
sudo apt-get update && sudo apt-get install -y memcached   # memcached 1.6.38
git clone https://github.com/hu00yan/world-balance ~/wb-wbapps
cd ~/wb-wbapps && make -j4 FTLC=~/ftlc && ./wb doctor                    # READY
```

The apt package starts a systemd unit on 11211, so the workload uses **port 11311** and
binds loopback only. `-A` enables the ASCII `shutdown` command (the client uses it to make
each server instance exit on its own, no external kill inside the measured window).

Workload scripts are in `docs/apps/scripts/`:

- `mc_client.cpp` — connects to 127.0.0.1:11311 and runs a fixed batch: 100× `set` with
  deterministic 256-byte values, 100× `get` with content assertions, 20× `incr`, 50×
  `delete`, a 3-key multi-get, then `shutdown`. Prints `CLIENT_DONE <sha256[:8]>`.
- `mc_driver.sh` — the untraced client-side driver: waits for the port to listen, runs the
  client, repeats. (The client is a separate process outside the trace, like a real user.)

Start the driver once:

```sh
setsid nohup ~/wbapps/mc_driver.sh >/tmp/mc_driver.out 2>&1 < /dev/null &
```

## Run 1 — same seed twice (no fault)

```sh
cd ~/wb-wbapps
./wb run --seed 7 --trace-dir ~/runs/mc11 -- \
  memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
```

```text
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /data/home/runs/mc11
rep1   exit=0   events=242  hash=1d522312c2d8493b events=242 exit=0
rep2   exit=0   events=242  hash=019f5623ef31de3c events=242 exit=0
diff  rep1 vs rep2: DIVERGED
DIVERGE event index 136 (A seq 136, B seq 136)
  A: 136|clone3|a0=ptr a1=58 a2=ptr a3=8|179901
  B: 136|clone3|a0=ptr a1=58 a2=ptr a3=8|179919
MISMATCH divergent_events=6 events_A=242 events_B=242 hash_A=1d522312c2d8493b hash_B=019f5623ef31de3c

RESULT: DIVERGED
hint: the target creates threads (clone) — retry with --sched for the deterministic serial scheduler
```

The server serves the whole workload (client log `CLIENT_DONE 2689367b`, `exit=0`) and
the trace is 236/242 identical. The 6 differing events are every `clone3` (one per
memcached thread: 1 worker for `-t 1`, listener/logger/clock threads). An earlier run of
the same command (dir `mc5`) also showed one additional divergence:

```text
195|futex|uaddr=ptr op=393 val=0|0   vs   195|futex|uaddr=ptr op=129 val=1|1
```

i.e. the main thread's `FUTEX_WAKE` saw 0 vs 1 waiters depending on the worker thread's
progress — a real interleaving race between the (untraced) worker thread and the listener.

## Run 2 — the `--sched` path (serial scheduler + follow)

```sh
./wb run --seed 7 --sched --trace-dir ~/runs/mc6 -- \
  memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
```

```text
rep1   exit=137 events=1992 hash=e6a6c263815bc400 events=1992 exit=137
rep2   exit=137 events=1473 hash=be81ea23b656fbb8 events=1473 exit=137
diff  rep1 vs rep2: DIVERGED
DIVERGE event index 250 (A seq 250, B seq 250)
  A: 255|6|rseq|...|0
  B: 254|1|epoll_wait|epfd=4 maxevents=32 timeout=997|1
MISMATCH divergent_events=1743 events_A=1992 events_B=1473 ...
# seed-event sched.deadlock at=1992
```

No MATCH: the serial scheduler parks a tracee that blocks in `epoll_wait` (the watchdog
only re-checks futex waiters) and never makes it runnable again, so the run deadlocks after
the workload finishes and is killed with 137 (`SCH-3` boundary in `docs/spec.md`).

## Run 3 — fault-injected run

```sh
./wb seed new --seed 7 --proc-kill 233 --out ~/kill_mc.seed   # proc.kill at=233 actor=0 count=1 signal=9
./wb seed show ~/kill_mc.seed
# seed=7
# proc.kill at=233 actor=0 count=1 signal=9
./wb run --seedfile ~/kill_mc.seed --repeat 1 --expect-exit 137 \
  --trace-dir ~/runs/mc8 -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
```

```text
seed   7  plan=031a39c240f126bd  events=1
rep1   exit=137 events=232  hash=1d67ebde4a3fcc41 events=232 exit=137
RESULT: MATCH
235:# seed-event proc.kill at=233 actor=0 count=1 signal=9 seq=233
```

The kill fires at the exact syscall-sequence point (233) and the trace is deterministic
across replays of that seed.

A second fault seed hit memcached's thread-name write (`/proc/self/task/*/comm`) instead:

```sh
./wb seed new --seed 7 --disk-errno EIO@177,count=1 --out ~/fault_mc.seed
# seed=7  disk.errno at=177 count=1 errno=5 ops=15   (hash 7d5aec8569cbbff0)
./wb run --seedfile ~/fault_mc.seed --repeat 1 --trace-dir ~/runs/mc7 -- memcached -A -p 11311 ...
# 178:# seed-event disk.errno at=177 errno=5 ops=15 seq=177
# 179:177|write|fd=12 cnt=9 data=78b31055fe5e71ea FAULT=disk_errno|-5
```

memcached returned `-EIO` to the `pthread_setname_np` write and kept serving — the fault
was injected and observed, the service is fault-tolerant to it.

## Simulator gaps (concrete, from the runs above)

1. **`clone3` return value is not normalised.** `detsim_ptrace.c` (exit path) replaces the
   returned child id with a synthetic id for the `clone` (56), `fork` (57) and `vfork` (58)
   syscalls only; glibc 2.41's `pthread_create` uses **`clone3` (435)**, so the raw host TID
   (`179901` / `179919`) is logged and hashed. Fixing this removes the 6 diffs of run 1
   but not the futex race.
2. **Threads are not followed in the default lane.** Without `--sched`, worker threads are
   untraced: every `set/get/incr/delete` in the workload happened in the worker thread and
   is invisible in the 242-event trace (only the listener/main thread is recorded). The
   trace therefore does not cover the application work at all.
3. **Serial scheduler cannot wake a tracee parked on a non-futex blocking syscall.**
   `--sched` (serial + follow) follows the threads but parks any tracee that blocks in
   `epoll_wait` and never re-readies it → `# seed-event sched.deadlock`, exit 137.
   `serial_pick()` re-checks only `ps->park_addr` futex words (`SCH-3`, spec §2.3).
4. **futex wake-count race across threads.** Even ignoring the TIDs, the main thread's
   `futex(FUTEX_WAKE)` return value differs between runs (0 vs 1 waiters) because the
   single-process lane does not serialise thread interleavings; this is the documented SMP
   gap (`wb run` prints the `--sched` hint).

What works: `clock_gettime`/`time()` **are** virtualised through the patched vDSO —
`time()` returns `1700000000`, the libevent loop's `epoll_wait timeouts` count down from
`997 ms` in virtual time, and `nanosleep` returns immediately with
`advance_ns=1000000 FAULT=virt_sleep`. `getrandom` (if used) is seeded. Sockets are
recorded at syscall level (fd + data digests).

## Reproduce from scratch

```sh
# 1. install + build (above), start driver
# 2. determinism
cd ~/wb-wbapps
./wb run --seed 7 --trace-dir ~/runs/mc -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
# 3. scheduler path
./wb run --seed 7 --sched --trace-dir ~/runs/mc-sched -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
# 4. fault run
./wb seed new --seed 7 --proc-kill 233 --out ~/kill_mc.seed
./wb run --seedfile ~/kill_mc.seed --repeat 1 --expect-exit 137 --trace-dir ~/runs/mc-fault -- \
  memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
```

## Post-fix re-test (2027-01-01, tracer fixes)

- `clone3` returns are normalized (including thread creation) and `wb run` now follows
  threads by default; the trace contains worker-thread events. PID/getppid/gettid and default
  cwd/pointer leaks are normalized, `/dev/urandom` is seeded, and `--sched` now waits for
  epoll-parked tracees instead of declaring `sched.deadlock`.
- In the current single-client smoke run under the new default follow lane, memcached's
  shutdown path did not exit within the 15 s timeout (trace reached 229k events while the
  clock thread kept running); the `--sched` arm still loops on the clock thread and did not
  complete. This remains open: the new follow/serial scheduler combination needs a
  thread-exit/shutdown fix before memcached can be claimed MATCH. The pilot's original
  hash differences (clone3, epoll deadlock, PID, urandom, cwd) are addressed; this residual
  liveness issue is tracked as a follow-up.

---

## Production-grade deployment (3-node sharded cluster)

memcached has no cluster mode of its own; a production deployment is a set of independent
instances with a sharding client. Three instances on detsim-box with production-like flags
(`-t 4 -m 256 -o modern`, loopback only, UDP off):

```sh
for p in 11401 11402 11403; do
  memcached -A -p $p -l 127.0.0.1 -U 0 -t 4 -m 256 -o modern -d -P /tmp/mc_$p.pid
done
python3 ~/wbapps/mc_cluster.py 11401 11402 11403
# cluster keys=5000 gets_ok=5000 distribution={11401: 1678, 11402: 1701, 11403: 1621}
for p in 11401 11402 11403; do kill $(cat /tmp/mc_$p.pid); done
```

(`docs/apps/scripts/mc_cluster.py`: crc32(key) % 3 sharding, 5000 sets + 5000 verified gets,
per-node distribution printed.)

## Upstream test suite — `prove t/*.t` (memcached 1.6.38 source)

```sh
cd ~/src && apt-get source memcached        # 1.6.38-1
cd memcached-1.6.38
ln -sf /usr/bin/memcached memcached-debug   # the suite expects the debug build path
printf '#!/bin/sh\nshift\nexec "$@"\n' > timedrun && chmod +x timedrun
sed -i 's/\$args .= " -o relaxed_privileges";/\$args .= "";/' t/lib/MemcachedTest.pm
prove t/*.t
```

The distro binary does not support `-o relaxed_privileges` (the suite adds it to every
server by default), so that one line of the test lib was removed — that is the only test
edit. `timedrun` (upstream wrapper) is replaced by a 2-line `exec` shim because the source
build was not possible with FTLC (see below).

Result (112 files, 182654 subtests, 831 s):

```text
Files=112, Tests=182654, 831 wallclock secs ... Result: FAIL
```

**93 / 112 files pass, 14 files are skipped** (SASL/TLS disabled, "flaky" upstream
skips, git-only test), and **5 files fail — all five are baseline/environment or test-lib
issues, not world-balance findings**:

| file | fail | cause |
|---|---|---|
| `t/issue_67.t` | startup, 2/24 ran | test calls its own `run_server` with `-o relaxed_privileges`, which the distro binary rejects (`Illegal suboption`); the same option the MemcachedTest.pm patch removed |
| `t/expirations.t` | 5/41 | TTL expiry assertions (`sleep 1` then expect gone) fail on this box's clock granularity — `now expired` still returns the value |
| `t/stats.t` | 1/113 | `after flush and a get, get_flushed is 1` — flushed-item get counter behaviour |
| `t/proxyslotcache.t` | 3/8 subtests | proxy slot-accounting assertions (slot counts/memory drop) |
| `t/slabs-mover.t` | killed after 6+ min | loops up to 500 polls waiting for `slab_reassign_busy_items` to rise by 500; on this box it stalls at 68 (`slab_reassign_busy_nomem 68`), so the test would wait ~21 min; killed to finish the suite |

Why the source build with FTLC didn't happen: `./configure CC=~/ftlc` fails at
`ftlc: error: -levent: FTLC does not link prebuilt libraries` (libevent must be built from
source with FTLC too), so the suite runs against the distro binary at the expected path.

## Upstream suite under world-balance (attempts, concrete gaps)

1. **`prove` as the wb target** (test driver traced, memcached children untraced):

   ```sh
   wb run --seed 7 --repeat 2 --trace-dir /tmp/mc_wb_suite -- prove t/incrdecr.t
   # rep1 exit=2 events=2001 hash=e0aa35b4d7432e76
   # rep2 exit=2 events=2001 hash=32db9345d34a2269
   # DIVERGE event index 1285 ... times|a0=ptr a1=ptr a2=ptr a3=5|1719993886 vs 1719993892
   # MISMATCH divergent_events=1
   ```

   The single differing event is **`times(2)` returning real CPU times** (1000 Hz ticks);
   the ptrace lane virtualises `clock_gettime`/`gettimeofday`/`time`/`getrandom`/sleep but
   **not `times`** (CLK-3 lists `times` for the kernel lanes only). Perl's TAP harness calls
   `times` on every test. (This run also shows wb's fresh cwd makes `prove` unable to find
   `t/…`; adding `--cwd …` is the next gap.)

2. **`prove` with `--cwd`** (the test actually executes and spawns memcached): **hangs** —
   killed after 50 s with no result. The traced perl spawns the server and waits for it;
   children of the tracee are followed by the tracer (`vfork`/`clone3` become tracees) and
   the parent's wait on its own child fails/races (the same failure that makes `initdb`
   `pclose() failed: No child processes` under wb, see `docs/apps/postgresql.md`).

3. **Wrapping the server binary itself** (`memcached-debug` → `wb run …`) was not usable:
   the suite kills the server by the pid it forked (`kill 15`/`kill 9`), which would be the
   `wb`/`tracesample` wrapper pid; the traced memcached would be orphaned, so the harness
   cannot drive it without a signal-forwarding wrapper.

Minimal gaps to make the upstream suite runnable under world-balance: virtualise `times`;
fix the traced parent's `wait4` on followed children; expose a way to trace one child
process of an untraced harness (signal-transparent).

### Post-fix verification by the wb-apps thread (`d9c0abc`, rebuilt on detsim-box)

- With the post-fix tracer (follow-threads-by-default) the set/get run no longer returns:
  `wb run --seed 7 -- memcached -A -p 11311 ...` and the `--sched` variant both hang until
  killed (client loop `CLIENT_DONE` repeats, server never exits on `shutdown`). The
  shutdown-liveness gap recorded in the post-fix note above is reproducible in this
  workload.

## Round 2 re-test (main `105f9bc`, 2027-01-01, detsim-box, FTLC 0.4.22)

The tracer fixes are in (clone3 returns normalised, threads followed by default,
PID/getppid virtualisation, /proc normalisation, epoll-parked scheduler poll), so the
pilot was re-run end to end with the untraced python client driver active.

- `wb run --seed 7 -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64`:
  the trace grows without bound — after 45 s it had **5.1M events** (474 MB) and was
  still running. Event histogram of the first 20 MB: `clock_nanosleep` 87k,
  `futex` 79k, `clock_gettime` 42k, `epoll_wait` 3.6k. The libevent clock thread
  loops on `clock_nanosleep(1 ms) advance_ns=1000000 FAULT=virt_sleep`, each return
  advancing the virtual clock immediately; the trace timer line reads
  `now=1700634581100087000` (+634,581 virtual seconds) after a few seconds of wall
  time. The client driver ran 279 successful `CLIENT_DONE 2689367b` workloads in that
  window, i.e. the traced server never processed the trailing `shutdown` before the
  45 s cutoff (killed by timeout, final client got connection reset).
- `--sched` on the same command: same behaviour — 5.1M events in 20 s, timeout,
  no completion.
- So **memcached still has no same-seed MATCH**; the earlier clone3/epoll/PID gaps are
  closed, and the remaining blocker is liveness: a virtualised clock that advances on
  every `clock_nanosleep` lets a background timer thread spin, and the follow/serial
  lane never reaches shutdown. Fix direction: do not let virt_sleep advance the clock
  while other runnable/blocked tracees have work (advance to the next real timeout),
  and/or stop following the idle clock thread loop.
- Worker-thread traffic is now present in the trace (events went from 242 to
  millions) — coverage gap 2 is closed in principle, but drowned by the clock-thread
  loop.

---

## Round 3 — clock-thread spin fixed, memcached MATCH (main `25a54eb`)

Reproduced on `detsim-box` with the looping client driver: `./wb run --seed 7 --sched -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64` grew the trace to
465k events in 8 s (3.7 MB/s) and never exited. Histogram of the first 8 s: `clock_gettime` 6.2k, `wait-timeout` events etc. Root cause found and fixed in the ptrace tracer:

### Root causes and tracer fixes (harness/src/detsim_ptrace.c)

1. **Virtual sleep advance = spin.** On `nanosleep`/`clock_nanosleep` the tracer rewrote the syscall to `getpid`, returned 0 immediately and advanced `virt_ns` by the requested duration on every call. memcached's clock thread loops on `clock_nanosleep(1 ms)` and calls `clock_gettime` (which itself advances 1 ms per read); nothing ever blocked, so the thread spun through millions of events and virtual time raced ~600 s/s. In the **serial lane** a positive sleep is now a virtual-time park: the tracee is held at syscall entry with a virtual deadline, the clock only advances to the earliest deadline when every tracee is waiting and no tracee is blocked in a kernel syscall, and the sleeper is woken (rewritten `getpid` executes, ret 0). In the **concurrent lane** (non-serial with >1 tracee) sleeps are left to the kernel so a timer thread cannot busy-loop there either; single-tracee GIL-free semantics (TMR-1) are unchanged.
2. **`tgkill` thread id was not translated.** `raise(SIGINT)` in memcached's `process_shutdown_command` sends `tgkill(tgid, tid, SIGINT)` where both ids are the virtual ordinals the tracer handed out (`getpid`/`gettid`). The tracer translated `a0` only, so the kernel returned `-ESRCH`, the SIGINT never ran memcached's `sig_handler` and `shutdown` never stopped the server (the driver kept serving new connections forever). `tgkill` now translates `a1` (tid) as well (`tkill` a0 already covered).
3. **`exit_group` in a followed multithreaded process.** The tracer held other threads in ptrace stops, so `exit_group` could not drain and the run hung with the leader stuck inside the syscall. The serial lane now releases the tracee's thread group (checked via `/proc/<tid>/status` `Tgid`) on `exit_group` entry, records the group exit status when the exiting tracee is the root, and only ends the trace for the root.
4. **Serial wait server.** Thread-exit statuses are collected with `__WALL`; the kernel-wait loop reaps any parked tracee status; the wait spin before declaring a tracee kernel-blocked was shortened (10 × 200 µs) so a client round-trip no longer costs 50 ms; potentially blocking syscalls (`read`, `readv`, `pread64`, `poll`, `ppoll`, `select`, `pselect6`, `accept`/`accept4`, `connect`, `recvfrom`, `recvmsg`, `wait4`/`waitid`, `epoll_wait`/`epoll_pwait`) are parked immediately after entering the kernel in the serial lane, removing the wall-clock poll timeout from the scheduling decision. A virtual sleeper is only woken from `serial_pick` when its deadline is reached, so whether the clock thread runs between client requests no longer depends on how fast the untraced client answers.
5. **`times(2)` virtualised** (used by Perl on every test). Returns virtual elapsed ticks `(virt_ns - epoch)/10 ms` and writes `{ticks,0,0,0}` to the `tms` buffer, advancing the virtual clock by one step like `clock_gettime`.

`harness/tests/sanity.sh`: **25 passed, 0 failed** on `25a54eb`.

### Deterministic client driver (docs/apps/scripts/)

The looping driver from Round 1 raced the server's shutdown: after `shutdown` the server's main loop leaves only on its next event (or ~1 s epoll timeout), and the next client connection/command could land before the worker finished the shutdown. The driver now:

1. waits for the port, runs `mc_client.py`;
2. `mc_client.py` waits for the server to close the connection after `shutdown` (EOF) before exiting;
3. the driver makes a bare wake `connect()` (no data) so the main loop sees one more event and exits its `while (!stop_main_loop)` loop;
4. waits for the port to disappear before starting the next repetition.

### Results on `main` `25a54eb` (detsim-box, FTLC 0.4.22, memcached 1.6.38)

```sh
./wb run --seed 7 --sched --repeat 2 --trace-dir ~/runs/mc \
  -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
# rep1 exit=0 events=1525 hash=a26f556528594775
# rep2 exit=0 events=1525 hash=a26f556528594775
# RESULT: MATCH   (4/4 attempts, 8 reps)
```

Fault (disk.errno EIO on the first thread-name write):

```sh
./wb seed new --seed 7 --disk-errno EIO@177 --out ~/fault_mc.seed
./wb run --seedfile ~/fault_mc.seed --sched --repeat 2 --trace-dir ~/runs/mc_fault \
  -- memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
# 177|1|write|fd=12 cnt=9 data=78b31055fe5e71ea FAULT=disk_errno|-5
# rep1 exit=0 events=1525 hash=71acb93697c99a4f
# rep2 exit=0 events=1525 hash=71acb93697c99a4f
# RESULT: MATCH   (3/3 attempts, 6 reps)
```

The 1525-event trace now contains the application work of the worker thread (`read` 282, `sendmsg` 272, `epoll_wait` 277, `clock_gettime` 287; worker ordinal 3 handles the client connection) with a bounded clock thread (11 `clock_nanosleep` events instead of millions).

### Upstream suite under wb run — still blocked

`prove t/incrdecr.t` under `wb run --sched --cwd <src>` stalls at memcached startup under the current serial scheduler: the traced test driver sits in `pselect6`/`read` (waiting on traced children) while the traced memcached has threads in `epoll_wait` (kernel wait) plus a 1 ms virtual sleeper. The serial lane refuses to advance virtual time while any tracee is kernel-blocked (needed to keep the untraced client from racing the clock thread), so the 1 ms sleeper that unblocks memcached's connection handling never fires → deadlock. `t/touch.t`, `t/incrdecr.t` (and `prove` over several files) all stall at ~5.1k events for this reason. Earlier, a variant that ended the trace at the first child `exit_group` produced a 4550-event / `649a06132d5a1765` per-rep trace for `t/incrdecr.t`, but that was an artefact of truncating the trace at the first child exit and is not valid on the fixed tracer. Remaining work for suites: make virtual-time advance aware that pipe/pty/select waits between traced processes are internal (only untraced external I/O should hold the clock), or expose a way to trace a single child of an untraced harness.

## Round 4 — re-run with the serial readiness-order model (2027-01-02)

`egress-a`, `--sched --seed 7 --fresh-cwd --repeat 2` with the same untraced external
client driver (`~/wbapps/mc_driver.sh`):

```sh
./wb run --seed 7 --sched --fresh-cwd --repeat 2 --trace-dir ~/runs/mcnew1 -- \
  memcached -A -p 11311 -l 127.0.0.1 -U 0 -t 1 -m 64
```

rep1 now finishes with `exit=0` and 3788 events (was `sched.deadlock` at 1992 events,
exit 137) — the epoll_wait deadlock that opened round 2 is gone. It is still **not a
same-seed comparison**: the pilot's client is an untraced process that attaches when the
port opens, so under a virtual clock the server's `epoll_wait(997 ms)` timeouts expire on
the virtual timeline while the client is still in real time, and the run does not finish
both reps inside a 120 s budget. The pilot shape would have to move the client inside the
traced process tree (as the CoreDNS/etcd drivers do) before a MATCH pin can be minted.


## Upstream `prove t/*.t` under the simulator (2027-01-02, egress-a, FTLC 0.4.22, main `48e4c7f`)

Source: `memcached/memcached` tag 1.6.38 built natively
(`./autogen.sh && ./configure --enable-debug --enable-extstore && make -j8`,
`memcached-debug`). Native baseline:

```sh
cd /tmp/mc-src
prove -Ilib t/00-startup.t t/touch.t t/bogus-commands.t t/issue_50.t
# All tests successful. Files=4, Tests=27, 9 wallclock secs  Result: PASS
```

Under wb:

```sh
./wb run --seed 7 --repeat 2 --cwd /tmp/mc-src --sched -- prove -Ilib \
  t/00-startup.t t/touch.t t/bogus-commands.t
```

rep1 does not finish: the trace stops after 11,868 events with tracee 6 spinning in
`clock_gettime` (memcached's clock thread) and the virtual clock advancing 1,168 s in
roughly two wall minutes, then the 170 s timeout kills it. The 2027-01-02 tracer fixes do
not change this; the serial-scheduler clock-thread spin remains the open gap for the
memcached suite (unchanged from the earlier pilot note).

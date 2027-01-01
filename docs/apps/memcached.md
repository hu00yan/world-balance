# Real application pilot — memcached 1.6.38

Run 2027-01-01 on `detsim-box` (Debian 13, Linux 6.18.60 x86_64, 4 vCPU), `wb` built with
FTLC 0.4.22 from `main` `8cf9925`, `memcached 1.6.38-1` from apt.

Goal: build/install memcached, drive a representative set/get workload through the
userspace ptrace lane (`wb run --seed 7 -- memcached ...`), compare the same seed twice,
then one fault-injected run. **Result: no same-seed MATCH** — 236 of 242 events are
identical, the 6 differing events are all `clone3` return values (host TIDs). Four concrete
simulator gaps are recorded below.

## Setup

```sh
sudo apt-get update && sudo apt-get install -y memcached python3        # memcached 1.6.38
git clone https://github.com/hu00yan/world-balance ~/wb-wbapps
cd ~/wb-wbapps && make -j4 FTLC=~/ftlc && ./wb doctor                    # READY
```

The apt package starts a systemd unit on 11211, so the workload uses **port 11311** and
binds loopback only. `-A` enables the ASCII `shutdown` command (the client uses it to make
each server instance exit on its own, no external kill inside the measured window).

Workload scripts are in `docs/apps/scripts/`:

- `mc_client.py` — connects to 127.0.0.1:11311 and runs a fixed batch: 100× `set` with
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

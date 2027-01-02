# nginx under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
`nginx/1.24.0 (Ubuntu)`. World-balance `main` `105f9bc` (re-verified; originally `99c1250`) (includes the real-app tracer
fixes from the sibling pilot, per-tracee `ps->seq`, the deterministic serial scheduler
rewrite, `wait4`/`waitid` PID translation, `/proc/*/stat` normalization, and per-syscall
argument-count digests). `egress-a` was reached for the generic `waitpid` and `unshare`
checks; the nginx and Redis serving pilots ran on egress-b.

## 1. Install, build, doctor

```sh
sudo apt-get install -y nginx                          # 1.24.0 (Ubuntu)
cd ~/wb-apps/world-balance
make FTLC=$HOME/ftlc-x64-linux -j4 all                 # ftlc 0.5.11 (x64-linux)
./wb doctor                                            # READY, self-test hash 51e68216b16649cf
```

## 2. Production config vs. wb

The distro config (`/etc/nginx/nginx.conf`: `worker_processes auto; master_process on`)
spawns a master + N workers. Under the ptrace lane that is N+1 tracees with a worker pool
built at run time; the `--sched` serial scheduler switches only at a static
`sched.pick at= actor=` plan and treats "all tracees parked" as `sched.deadlock`. The
deterministic pilot therefore uses one nginx process (`master_process off; daemon off;`)
with `worker_connections 16`.

## 3. Deterministic single-process workload

Driver: [`apps/nginx/nginx_driver.c`](../../apps/nginx/nginx_driver.c). Writes `nginx.conf`,
`html/index.html`, `html/static.txt` (with `utimensat` pinned mtime, see §5.4), forks
`/usr/sbin/nginx -p . -c nginx.conf`, issues four HTTP/1.0 GETs (`/`, `/static.txt`,
`/missing`, `/`), then SIGTERMs its process group.

Config shape:

```
user root;
worker_processes 1;
master_process off;
daemon off;
pid nginx.pid;
error_log logs/error.log crit;
events { worker_connections 16; }
http {
  access_log logs/access.log combined;
  ...
  server { listen 127.0.0.1:<port>; root html; }
}
```

The PID in `nginx.pid` and in log lines is now virtualised by the tracer (getpid →
tracee ordinal) so no PID namespace is needed any more; before `cf1818d` the workload ran
under `unshare -rpf --mount-proc` to pin the PID (pid 2).

Build: `~/ftlc-x64-linux -std=gnu++23 -O2 -o nginx_driver nginx_driver.c`.

### 3.1 Commands and results (current main `99c1250`)

```sh
cd ~/wb-apps/world-balance
# config check (single process), inside a PID/userns wrapper
./wb run --seed 7 --sched --cwd /tmp/ngt --expect-exit 1 -- \
  /usr/bin/unshare -rpf --mount-proc /usr/sbin/nginx -t -p . -c wb.conf
#   rep1/rep2 exit=1 events=305 hash=345addc9546800f8  RESULT: MATCH

# serving workload, no namespace wrapper
./wb run --seedfile ~/wb-apps/nginx_sched.seed --fresh-cwd --sched -- ~/wb-apps/nginx_driver 18775
#   rep1 exit=0 events=335 hash=2ed4e24069c48cb9
#   rep2 exit=0 events=335 hash=2ed4e24069c48cb9
#   RESULT: MATCH
```

`nginx_driver` output now shows the four requests served with the virtual PID and virtual
clock (`[warn] 2#2`, `2023/11/14 22:13:20`), and `GET / bytes=383`,
`GET /static.txt bytes=281`, `GET /missing bytes=321`.

`sched seed` used (`~/wb-apps/nginx_sched.seed`): `sched.pick at=27..45 actor=2`
(the nginx child).

| run | result | hash |
|---|---|---|
| `nginx -t` (config check), userns + `--sched`, `--expect-exit 1` | **MATCH** events=305 | `345addc9546800f8` |
| serving 4 GETs, driver without namespace wrapper, `--seedfile nginx_sched.seed` | **MATCH** events=335 | `2ed4e24069c48cb9` |
| serving 4 GETs, previous scheduler (ordering race) | DIVERGED | `8588f0791d430135` vs `919a1ee848729f4c` |
| serving 4 GETs, earlier main `8cf9925` + sockaddr fix, userns route | DIVERGED | `a0dbfcc94ad50307` vs `ab42b97c68a0696b` (480 ev), `059c669cba88658f` vs `06fa3d0ed805e9db` (608 ev) |
| serving 4 GETs with `unshare` on `cf1818d` | MATCH `91992d66d994d3f0` 3362 ev but **nginx never started** (`unshare: waitpid failed: No child processes`) — not a serving run | — |
| fault run (`disk.errno at=1 errno=EIO ops=1 count=2 path=access.log`, `8cf9925`) | DIVERGED | `f0ccdef862257c3a` vs `7285e73c714862e4` (481 ev) |

The trace is now fully deterministic for the two-process serving workload; the prior
`accept4`/`writev`/`close` ordering race, teardown hang and PID/clock leakage are fixed by
`99c1250`. Generic scheduling sanity after the same commit:

```sh
cd ~/wb-latest2
./wb run --seed 7 --sched -- /tmp/wait_test        # MATCH events=6 hash=de3471509ad7fd3c
./wb run --seed 7 --sched -- /usr/bin/unshare -rpf --mount-proc /bin/true
#   MATCH events=155 hash=bb9210027fd46d55  exit=0
```

## 4. Upstream test suite (nginx-tests)

```sh
cd /tmp && curl -sSL -o nginx-tests.tar.gz \
  https://github.com/nginx/nginx-tests/archive/refs/heads/master.tar.gz && tar xzf nginx-tests.tar.gz
cd nginx-tests-master
# distro nginx lists dynamic modules -> install libnginx-mod-* and point the harness at them
TEST_NGINX_BINARY=/usr/sbin/nginx TEST_NGINX_MODULES=/usr/lib/nginx/modules \
  prove -j4 -Ilib access_log.t addition.t auth_basic.t autoindex.t body.t charset.t \
  gzip.t headers.t http_host.t index.t limit_req.t not_modified.t proxy.t rewrite.t \
  stub_status.t upstream.t
# All tests successful. Files=16, Tests=342, 9 wallclock secs → Result: PASS
```

`access.t` skips with "no inet6 support" in this container. 512 `*.t` files exist; 16 core
files / 342 assertions passed in 9 s; the rest were not run in this session.

Under wb: `./wb run --seed 7 --cwd /tmp/nginx-tests-master -- prove -Ilib access_log.t`
diverged at event 64 (`read fd=4 cnt=4` — Perl seeding from `/dev/urandom` before the
urandom fix; needs a re-run on `cf1818d`).

## 5. Simulator gaps found

1. **PID embedded in program output is not virtualised** — nginx writes its PID into
   `nginx.pid` (pwrite data digest) and log lines. Fixed partly by `cf1818d`
   (getpid returns the tracee ordinal), so the file content is now deterministic without
   a PID namespace.
2. **Uninitialised `sockaddr_un` padding was hashed** — glibc's nscd probe inside
   `getpwnam` builds a 110-byte `sockaddr_un` with uninitialised tail bytes; connect/bind
   digested all 110 bytes → identical runs diverged. `digest_sockaddr()` (in `cf1818d`)
   now hashes family + path up to NUL.
3. **Syscall seq assigned at exit, not entry** — the global `S->seq` was read when the
   event was logged at syscall exit, so two tracees could log the same seq or be off by
   one. This thread's fix: `ps->seq` captured at entry (`handle_stop`), used by
   `tr_event` (proc.pause still bumps `ps->seq` with the window). Without it the
   nginx/Redis two-process traces diverged at `235|1|read` vs `235|2|writev`.
4. **Filesystem timestamps are real wall time** — `Last-Modified`/`ETag` in nginx's
   response come from the file's mtime, which differs per run; the driver pins mtime with
   `utimensat(1700000000)`.
5. **Serial scheduler (`--sched`) ordering race between two active tracees** — fixed in
   `99c1250`. The serial loop now waits only on the selected tracee's pid (so stops from
   a parked sibling cannot steal the scheduler turn), polls parked tracees in ordinal
   order, and consumes a new child's initial stop before resuming it. nginx serving now
   matches at 335 events.
6. **Serial scheduler teardown hang after SIGTERM** — fixed by the same rewrite: both
   tracees exit cleanly (`exit=0`) and the run completes in seconds.
7. **Every tracee parked in epoll_wait -> `sched.deadlock`** — fixed by the deterministic
   parked-stop poll (`serial_parked_stop`) in `99c1250`; the serving run completes in
   ~3 s and no longer needs a watchdog or `sched.deadlock` fallback.
8. **`unshare` inside the trace breaks on PID virtualization** — fixed in `99c1250` by
   translating `wait4`/`waitid` pid arguments/returns through the ordinal map. Verified:
   `unshare -rpf --mount-proc /bin/true` matches 155 events (`bb9210027fd46d55`) and a
   `fork` + `waitpid` child exits with the expected status (`de3471509ad7fd3c`).
9. **`/dev/urandom` reads** were unseeded (nginx-tests Perl harness) — `cf1818d` seeds
   them; re-run of the suite under wb still pending.
10. **No dynamic process-tree scheduling** — the distro multi-worker config
    (`worker_processes auto`) cannot be planned with static `sched.pick` events.
11. **`/proc/*/stat` reads leak real PIDs/start times** — fixed in `99c1250` by
    normalizing `/proc/.../stat` reads the same way as `/proc/meminfo` (`data=proc`).
12. **Generic syscall details hashed uninitialized argument registers** — fixed in
    `99c1250` with `ds_syscall_nargs()` per-syscall argument counts; e.g. `getpid`,
    `getppid` and `gettid` now record `args=none` and return virtual ordinals.

## Round 2 re-verification (main `105f9bc`, 2027-01-01)

Rebuilt `wb` on egress-b with FTLC 0.5.11 from `105f9bc` (the merge of the tracer fixes
and docs; Mac FTLC is 0.6.1) — same tracer code path as `99c1250`. Re-run:

| run | result | hash |
|---|---|---|
| `wb doctor` ptrace self-test | MATCH events=27 | `0590deaaa88ef387` |
| `nginx -t` userns + `--sched`, `--expect-exit 1` | **MATCH** events=302 | `99dc966f1c41ea91` |
| serving 4 GETs, `--seedfile nginx_sched.seed --fresh-cwd --sched` | **MATCH** events=335 | `eb95324e87eb5cbd` |

Both serving reps exit 0; no scheduler deadlock, no teardown hang. Gaps unchanged
(§5: multi-worker dynamic process tree, sched.pick static plan).


## Upstream suite under the simulator (2027-01-02, egress-a, FTLC 0.4.22, main `48e4c7f`)

Setup: nginx-tests master at `/tmp/nginx-tests`, distro nginx 1.24 with the dynamic modules
installed (`apt-get install libnginx-mod-http-geoip libnginx-mod-http-image-filter
libnginx-mod-http-perl libnginx-mod-http-xslt-filter libnginx-mod-mail libnginx-mod-stream
libnginx-mod-stream-geoip`), `TEST_NGINX_BINARY=/usr/sbin/nginx
TEST_NGINX_MODULES=/usr/lib/nginx/modules`.

Native baseline (16 core files):

```sh
prove -Ilib access_log.t addition.t auth_basic.t autoindex.t body.t charset.t gzip.t \
  headers.t http_host.t index.t limit_req.t not_modified.t proxy.t rewrite.t \
  stub_status.t upstream.t
# All tests successful. Files=16, Tests=342, 14 wallclock secs  Result: PASS
```

Single-file suite under wb (full run, both reps):

```sh
cd ~/wb-a && export TEST_NGINX_BINARY=/usr/sbin/nginx \
  TEST_NGINX_MODULES=/usr/lib/nginx/modules
rm -rf /tmp/nginx-test-*
./wb run --seed 7 --repeat 2 --cwd /tmp/nginx-tests --sched -- prove -Ilib addition.t
```

```text
rep1   exit=0   events=8889 hash=1e70de93ba8dcd0c events=8889 exit=0
rep2   exit=0   events=8889 hash=1e70de93ba8dcd0c events=8889 exit=0
diff  rep1 vs rep2: MATCH events=8889 hash=1e70de93ba8dcd0c exit_A=0 exit_B=0
RESULT: MATCH
```

`autoindex.t` alone is also a full MATCH: exit 0, 7,566 events, hash `69eb90f5e4e4d6f5`.
Each rep pair takes about 9 s.

Six-file slice (`addition.t autoindex.t charset.t index.t stub_status.t headers.t`):
rep1 completed in about 90 s with 47,985 events, 117/120 subtests passing; rep2 was still
running at 28,365 events when the 260 s budget killed the run. Rep1's failures are suite
semantics, not determinism: `stub_status.t` test 19 ("writing state", expects 2) and
`headers.t` tests 16/25 (`max-age=204...` expected, got 98,863,706 because nginx's virtual
clock says 2023-11-14 while the filesystem mtime is the real 2027-01-02). Four files
(`autoindex.t charset.t index.t stub_status.t`) report `Wstat: -1` in prove's summary even
though every subtest passed — prove loses the child exit status once several test files run
in one traced invocation.

Tracer gaps found and fixed for this suite (commit `de19871`):

1. `fcntl(F_SETOWN, pid)` was passed the virtual tracee ordinal; nginx's master/worker
   spawn failed with `fcntl(F_SETOWN) failed while spawning "worker process" (3: No such
   process)` and the master never exited, so Test::Nginx waited forever. Fixed by
   translating owner/scheduler/priority/sigqueue pids as well as wait/kill pids.
2. The accepted peer's ephemeral port (`accept: 127.0.0.1:50292` in nginx debug log) was
   kernel-assigned; rewritten to a deterministic seeded port on accept/accept4.
3. `siginfo.si_pid` (nginx logs `signal 3 (SIGQUIT) received from 937112`) leaked the host
   pid; rewritten to the sender's tracee ordinal (x86_64 siginfo preamble is 4 ints, so
   si_pid is at offset 16).
4. `wait4` on a child the tracer had already reaped returned ECHILD; synthetic wait status
   from the dead table now reproduces Tcl/popen-style waits.

# nginx under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
`nginx/1.24.0 (Ubuntu)`. World-balance `main` `cf1818d` (includes the real-app tracer
fixes from the other pilot thread: AF_UNIX sockaddr NUL digest, `/dev/urandom` seeding,
PID return virtualization, epoll serialization) + this thread's per-tracee sequence
number fix (below). `egress-a` could not be used: every `boxd machine exec egress-a`
timed out for the whole session (even `echo hi`), so the kernel/a4 and QEMU/cluster lanes
were not exercised.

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

### 3.1 Commands and results (current main + seq fix)

```sh
cd ~/wb-apps/world-balance
# config check (single process), inside a PID/userns wrapper
./wb run --seed 7 --sched --cwd /tmp/ngt --expect-exit 1 -- \
  /usr/bin/unshare -rpf --mount-proc /usr/sbin/nginx -t -p . -c wb.conf
#   rep1/rep2 exit=1 events=305 hash=345addc9546800f8  RESULT: MATCH

# serving workload, no namespace wrapper
./wb run --seedfile ~/nginx_sched.seed --fresh-cwd --sched -- ~/wb-apps/nginx_driver 18772
#   rep1 exit=0 events=335 hash=8588f0791d430135
#   rep2 exit=0 events=335 hash=919a1ee848729f4c
#   DIVERGED at index 239: A 239|2|close|fd=9  B 240|1|close|fd=4
#   RESULT: DIVERGED
```

`sched seed` used (`~/nginx_sched.seed`): `sched.pick at=27..40 actor=2` (the nginx child).

| run | result | hash |
|---|---|---|
| `nginx -t` (config check), userns + `--sched`, `--expect-exit 1` | **MATCH** events=305 | `345addc9546800f8` |
| serving 4 GETs, driver without namespace wrapper, `--seedfile nginx_sched.seed` | DIVERGED (event order race) | `8588f0791d430135` vs `919a1ee848729f4c` |
| serving 4 GETs, earlier main `8cf9925` + sockaddr fix, userns route | DIVERGED | `a0dbfcc94ad50307` vs `ab42b97c68a0696b` (480 ev), `059c669cba88658f` vs `06fa3d0ed805e9db` (608 ev) |
| serving 4 GETs with `unshare` on `cf1818d` | MATCH `91992d66d994d3f0` 3362 ev but **nginx never started** (`unshare: waitpid failed: No child processes`) — not a serving run | — |
| fault run (`disk.errno at=1 errno=EIO ops=1 count=2 path=access.log`, `8cf9925`) | DIVERGED | `f0ccdef862257c3a` vs `7285e73c714862e4` (481 ev) |

The HTTP workload itself runs end-to-end (access log shows the four requests with
statuses 200/200/404/200; response bytes match across reps). What is not yet stable is
the trace: two active tracees (`nginx_driver` client and `nginx`) still show an event
order/sequence race around `accept4` / `writev` / `close` even after the per-tracee seq
fix (`8588f079…` vs `919a1ee8…`).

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
5. **Serial scheduler (`--sched`) still has an ordering race between two active tracees** —
   after the seq fix, nginx serving diverges at `239|2|close` vs `240|1|close`; earlier
   runs diverged at `accept4`/`openat`. Blocker for a same-seed MATCH on a serving
   workload.
6. **Serial scheduler hangs at teardown when the server exits after SIGTERM** — often
   rep1/reps never close; or the deadlock path kills the root (`exit=137`, needs
   `--expect-exit`).
7. **Every tracee parked in epoll_wait -> `sched.deadlock`** — improved by `cf1818d`
   (serialize parked epoll/socket tracees), still slow: each parking costs a 50 ms
   watchdog, which is why multi-process runs take seconds-to-minutes for ~300 events.
8. **`unshare` inside the trace breaks on PID virtualization** — `cf1818d` makes
   `getpid()` return the tracee ordinal; `unshare(1)` then calls `waitpid(<ordinal>)` and
   fails with `No child processes` (exit 1) before it runs its child. Workaround: don't
   use `unshare` as the traced root; run the driver directly.
9. **`/dev/urandom` reads** were unseeded (nginx-tests Perl harness) — `cf1818d` seeds
   them; re-run of the suite under wb still pending.
10. **No dynamic process-tree scheduling** — the distro multi-worker config
    (`worker_processes auto`) cannot be planned with static `sched.pick` events.

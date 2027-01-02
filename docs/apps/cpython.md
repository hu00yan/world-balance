# Runtime application pilot — CPython 3.13.5

> Port note (2027-01-01): the Python stack was ported to C++ and removed from this repo.
> The workload script is now `docs/apps/scripts/py_stdlib_workload.cpp` (a C++ stdlib workload:
> json / hashlib / urandom / socket / threads / fork+pipe, all sha256-reduced, printing
> `WB_DONE <sha256[:16]>`; the `ssl` part is gone with the Python runtime). Everything below
> is the historical CPython-pilot write-up kept for the measurements; the `python3` commands
> in it refer to CPython under test, not to repo tooling.
>
> Port check (2027-01-01, egress-a, FTLC 0.4.22): `py_stdlib_workload` native prints
> `json c9b19d92…`, `hashlib cfec996f…`, `urandom …`, `socket a23907ba…`, `mp 5bf520cf…`,
> `threads 3427c158…`, `WB_DONE 73e3de95c5573fdf`; `./wb run --seed 7 --sched -- ~/wbapps/py_stdlib_workload`
> gives rep1 = rep2 (`events=83 hash=1560ec11d0887c75`) `RESULT: MATCH`.

Run 2027-01-01 on `detsim-box` (Debian 13, Linux 6.18.60 x86_64, 4 vCPU), `wb` built with
FTLC 0.4.22 from `main` `aa38077` (re-measured after the 2027-01-01 tracer refresh:
exit_group per thread group, times(2), concurrent-lane sleeps), CPython 3.13.5 (Debian python3.13, OpenSSL 3.5.7,
`libpython3.13-testsuite` installed).

Goal: run a stdlib-heavy script (json / hashlib / hmac / urandom / socket / ssl /
multiprocessing / threading) under `wb run --seed 7 --sched`, compare the same seed twice,
and run a slice of CPython's own test suite (`python -m test test_json test_hashlib
test_threading`) under `wb`. **Result: six of seven script parts are same-seed MATCH under
`--sched` and reproduce the native output digests byte-for-byte; the `multiprocessing` part
does not work under the ptrace lane (forked child exit status is lost, `wait4` → ECHILD),
and `python -m test` is not deterministic under wb (worker subprocess interleaving, real
`/proc/loadavg` in output, seeder collision on temp dirs; the 3-test run hangs).**

## Setup

```sh
sudo apt-get update && sudo apt-get install -y libpython3.13-testsuite   # python3 3.13.5 + 427 test modules
git clone https://github.com/hu00yan/world-balance ~/wb-wbapps
cd ~/wb-wbapps && git checkout aa38077 && make -j4 FTLC=~/ftlc && ./wb doctor   # READY
```

Workload scripts are in `docs/apps/scripts/`:

- `py_stdlib_workload.cpp` — deterministic stdlib workload. Parts: `json` (dumps/loads,
  sort_keys), `hashlib` (sha256/512/sha3/blake2b/shake_128, pbkdf2_hmac 100k, hmac),
  `urandom` (os.urandom(64)), `socket` (threaded loopback echo on 127.0.0.1:12843, 64 KiB),
  `ssl` (in-memory TLS handshake with `ssl.MemoryBIO` + app data), `mp` (fork `Pool(3)`
  map of 16 sha256 chains + `Pipe` to a `Process`), `threads` (4 threads hashing slices).
  Each part reduces to a sha256 hex digest; the last line is `PY_DONE <sha256[:16]>`.
  Pass a comma list as argv[1] to run only those parts (default: all seven).
- `py_wb_cert.pem`, `py_wb_key.pem` — test-only self-signed `CN=localhost` cert/key used by
  the `ssl` part (`/tmp/py_wb_cert.pem`, `/tmp/py_wb_key.pem` must exist; fixed paths so no
  random temp name appears in the trace).

```sh
mkdir -p ~/wbapps2 && cp docs/apps/scripts/py_stdlib_workload.cpp docs/apps/scripts/py_wb_*.pem ~/wbapps2/
cp ~/wbapps2/py_wb_cert.pem /tmp/py_wb_cert.pem && cp ~/wbapps2/py_wb_key.pem /tmp/py_wb_key.pem
chmod 600 /tmp/py_wb_key.pem
```

## Run 1 — stdlib workload, part by part under `--sched` (seed 7 × 2)

```sh
cd ~/wb-wbapps
for p in json hashlib urandom socket ssl threads; do
  ./wb run --seed 7 --sched --trace-dir ~/runs/pys-$p -- \
    ~/wbapps2/py_stdlib_workload $p
done
```

```text
part     rep1 exit/events/hash                         RESULT
json     0 / 1316 / 09fdbb399e4be69a                    MATCH
hashlib  0 / 1316 / 9c6ed6d41db1d746                    MATCH
urandom  0 / 1316 / aa701abf0d37f3cc                    MATCH
socket   0 / 1411 / 2d6507469249b103                    MATCH
ssl      0 / 1460 / 61b9ee4c126d7bbb                    MATCH
threads  0 / 1406 / 96d732800427230e                    MATCH
```

Combined non-mp set (the canonical MATCH hash for this doc):

```sh
./wb run --seed 7 --sched --trace-dir ~/runs/v2-pys-nomp -- \
  ~/wbapps2/py_stdlib_workload json,hashlib,urandom,socket,ssl,threads
# rep1 exit=0 events=1592 hash=37689a6be644732f
# rep2 exit=0 events=1592 hash=37689a6be644732f
# RESULT: MATCH
```

## Run 2 — output digests vs native (what wb actually changed)

The program output under wb (run through `tracesample --seed 7 --sched`) matches native
CPython for every part except `os.urandom`, which wb seeds:

```text
part      native                                                     wb seed 7                                                  wb seed 8
json      5f6ec19e...45f3f                                            5f6ec19e...45f3f                                           5f6ec19e...45f3f
hashlib   7fa56230...05e9098                                          7fa56230...05e9098                                          7fa56230...05e9098
urandom   <random each run>                                           4b7fae8e...ef0a2cdf                                          f82c5520...9f92d4c3
socket    a23907ba...b8f7e5e                                          a23907ba...b8f7e5e                                          a23907ba...b8f7e5e
ssl       dfa7fba2...d16e598f (plaintext + cipher name)               dfa7fba2...d16e598f                                         dfa7fba2...d16e598f
threads   3427c158...671d6e1ee                                        3427c158...671d6e1ee                                        3427c158...671d6e1ee
PY_DONE   f316b98d4c443860 (subset, native urandom)                  604215dfe2279954                                            f645f5fd5cd8f9be
```

`ssl` prints only the exchanged plaintext and the cipher name, so the TLS 1.3 handshake
(random nonces/key shares) does not disturb the digest; `getrandom` is seeded by wb.

## Run 3 — multiprocessing part → FAIL (gap G1/G2)

```sh
./wb run --seed 7 --trace-dir ~/runs/py-mp-r2 -- \
  ~/wbapps2/py_stdlib_workload mp          # default lane
# rep1 exit=1 events=2650 hash=32efb1903e8abd01
# rep2 exit=1 events=2690 hash=b3877bf5d6ca3237
# DIVERGE event 1897: A 1898|2|rt_sigprocmask...  B 1897|1|openat|...path=stat...
# RESULT: DIVERGED  (target exit=1: assert p.exitcode == 0)
./wb run --seed 7 --sched --trace-dir ~/runs/pys-mp -- \
  ~/wbapps2/py_stdlib_workload mp          # serial lane
# hangs; 23,060 events in 15 s of poll/clock_gettime/wait4(WNOHANG) spin, killed
```

Root cause, from a 10-line `multiprocessing.Process` + `Pipe` probe:

```text
1481|wait4|a0=<child> a1=ptr a2=0 a3=0|-10      # ECHILD: the tracer already reaped the child
1482|wait4|a0=<child> a1=ptr a2=1 a3=0|-10      # WNOHANG → ECHILD as well
got 10
exitcode None                                    # parent never sees the child's exit status
```

`Popen.wait()` in `multiprocessing.popen_fork` gets ECHILD from its traced child, so
`Process.exitcode` is `None` (and the worker handler spin-loops under `--sched`). The same
probe with `--follow`, without `--follow`, and under `--sched` fails the same way
(`--sched` is killed with exit 137 after 1,500 events).

## Run 4 — CPython's own test suite

Native baseline:

```sh
cd /tmp && python3 -m test test_json test_hashlib test_threading
# == Tests result: SUCCESS ==   All 3 tests OK.
# Total duration: 14.9 sec   Total tests: run=475 skipped=18
# Result: SUCCESS             (3/3 test files)
```

Under wb (default lane), the three-test invocation hangs:

```sh
cd ~/wb-wbapps && rm -rf /data/tmp/test_python_*
./wb run --seed 7 --cwd /tmp --trace-dir ~/runs/v2-pyc-3 -- \
  python3 -m test test_json test_hashlib test_threading
# HANGS: 33,919 events and no progress after 60 s (no rep1 line).
# Main pid parked in poll; regrtest worker children are clone3 children whose
# wait4 returns ECHILD (-10); rep1.out has "Warning -- reap_children() reaped
# child process ..." (see gaps).
```

Single test (`python3 -m test test_json`), two clean reps after
`rm -rf /data/tmp/test_python_*`:

```sh
./wb run --seed 7 --cwd /tmp --trace-dir ~/runs/v2-pyc-json -- python3 -m test test_json
# rep1 exit=0 events=25014 hash=24cb607ca095631c
# rep2 exit=0 events=25008 hash=7e1fcbd9b2d10849
# DIVERGE event 7084: A 7084|2|mmap...  vs  B 7084|1|clock_gettime...
# RESULT: DIVERGED        (both passed: [1/1] test_json)
```

Same test under the serial scheduler:

```sh
./wb run --seed 7 --sched --cwd /tmp --trace-dir ~/runs/v3-pyc-sched-json -- python3 -m test test_json
# rep1 exit=0 events=25019 hash=53f17e2b525761af
# rep2 exit=0 events=25016 hash=6106ec6ef494f1e8
# DIVERGE event 2650: 97-byte write(fd=1) — regrtest progress line
#   "0:00:00 load avg: 0.42 ..." vs "0:00:00 load avg: 0.39 ..."
# RESULT: DIVERGED
```

- `python3 -m test test_threading` (default lane): stalls at 8,185 events in 30 s
  (worker `wait4` → `-10` observed); killed.
- In-process unittest (no regrtest worker), `--sched` seed 7:
  `python3 -m unittest test.test_json` → rep1 exit=0, 24,700 events, trace hash
  `60a054203ee9d2bf` (finishes in ~30 s per rep).
- `python3 -m unittest test.test_json test.test_hashlib test.test_threading` natively:
  `OK (skipped=14)` in 24.7 s.

## Simulator gaps (concrete, from the runs above)

1. **`wait4` on a forked/cloned child returns `ECHILD` (-10).** The tracer follows the
   child and reaps its exit, so the parent's `wait4`/`waitpid` never sees a status. Breaks
   `multiprocessing.Process.join()` (`exitcode=None`, assertions fail → exit 1), CPython's
   `regrtest` worker model (`reap_children()` warnings, hang) and anything doing
   `subprocess` management. Reproduce: 10-line `Process` + `Pipe` probe, `wait4 → -10`.
2. **`--sched` deadlock with forked children + threads.** `multiprocessing.Pool(3)` under
   `--sched` spins in `poll` / `clock_gettime` / `wait4(WNOHANG)` (23,060 events in 15 s)
   and never exits (same `SCH-3` boundary as memcached's epoll park).
3. **Thread/process interleaving in the default lane.** `clone3` returns the raw host TID
   in one rep and the synthetic id (`1000001`) in the other; `pthread_create`/`fork`
   children are followed but the scheduler does not serialise them, so `execve` of a
   regrtest worker vs the main thread's `munmap`/`rt_sigprocmask` swaps order.
4. **`/proc/loadavg` and regrtest progress timing leak into stdout.** `python -m test`
   prints a real load average (`0.42` vs `0.39`, 97-byte write) — non-deterministic bytes
   in the trace even under `--sched`.
5. **Seeded RNG + deterministic temp names collide across runs.** `regrtest` derives its
   worker temp dir from `getrandom` (`test_python_worker_1æ`); with wb seeding `getrandom`,
   a leftover directory from a killed run makes the next run fail with `FileExistsError`
   until `/data/tmp/test_python_*` is removed. (Not a simulator bug per se — an interaction
   worth documenting for deterministic runs.)
6. **Resolved on `aa38077`:** the earlier build (`d6a0321`) killed in-process unittest
   under `--sched` with exit 137 at 7,855 events after the tests finished; on `aa38077`
   `python3 -m unittest test.test_json --sched` exits 0 with 24,700 events
   (`60a054203ee9d2bf`).

What works: `json`, `hashlib`/`hmac`/`pbkdf2`, `os.urandom` (seeded, differs per seed),
loopback TCP `socket` (threaded echo), `ssl` TLS 1.3 via `MemoryBIO`, and `threading`
(4 hashing threads) all MATCH under `--sched` and reproduce the native digests.

## Reproduce from scratch

```sh
# 0. build (above), copy scripts + cert to ~/wbapps2 and /tmp
cd ~/wb-wbapps
# 1. deterministic stdlib parts (MATCH)
./wb run --seed 7 --sched --trace-dir ~/runs/v2-pys-nomp -- \
  ~/wbapps2/py_stdlib_workload json,hashlib,urandom,socket,ssl,threads
# 2. part that fails (multiprocessing)
./wb run --seed 7 --cwd /tmp --trace-dir ~/runs/v2-py-mp -- ~/wbapps2/py_stdlib_workload mp
# 3. CPython suite
python3 -m test test_json test_hashlib test_threading                      # native: 3/3 OK
./wb run --seed 7 --cwd /tmp --trace-dir ~/runs/v2-pyc-3 -- python3 -m test test_json test_hashlib test_threading
```


## Upstream suite under the simulator — 2027-01-02 (egress-a, FTLC 0.4.22, main `48e4c7f`)

Debian/Ubuntu python3.12 with `libpython3.12-testsuite`. Native:

```sh
python3 -m test test_json
# 1 test OK.  Total duration: 20.4 sec  Total tests: run=170 skipped=1  Result: SUCCESS
```

Under wb with a fresh cwd per repetition (`wb run` default per-rep cwd, no `--cwd`):

```sh
./wb run --seed 7 --repeat 2 --sched -- python3 -m test test_json
# rep1   exit=0   events=40627 hash=2a4c4f2c4dbef414
# rep2   exit=0   events=40627 hash=2a4c4f2c4dbef414
# diff  rep1 vs rep2: MATCH events=40627 hash=2a4c4f2c4dbef414 exit_A=0 exit_B=0
# RESULT: MATCH
# rep1.out: Total tests: run=170 skipped=1 / Result: SUCCESS
```

Wall time: about 2 min 20 s for both reps (40,627 traced events). This supersedes the
earlier DIVERGED result in "Run 4": the remaining divergence was the 77-byte regrtest
progress write (`0:00:00 load avg: ...`) at event 3452.

Tracer gaps fixed while bringing the suite in:

1. `os.getloadavg()` on Linux uses `sysinfo(2)`, not `/proc/loadavg`; the struct now gets
   fixed loads/memory on sysinfo exit (commit `48e4c7f`). `/proc/loadavg` reads are also
   rewritten with a fixed value.
2. Children the tracer reaped before the parent's `wait4` now get a synthesized wait status
   instead of ECHILD (commit `de19871`), which is what the regrtest worker / Tcl exec model
   needs. Fork/clone returns missing from the proc table are registered on the fly so later
   `kill`/`wait4` arguments translate.
3. Using the default per-rep cwd (not `--cwd /tmp`) gives clean rep directories; a shared
   `--cwd /tmp` leaves `__pycache__`/`test_python_*` state that makes the first divergence
   a directory listing (getdents64) instead of a test result.

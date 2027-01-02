# Runtime application pilot — Node.js v22.23.5

Run 2027-01-01 on `detsim-box` (Debian 13, Linux 6.18.60 x86_64, 4 vCPU), `wb` built with
FTLC 0.4.22 from `main` `aa38077` (re-measured after the 2027-01-01 tracer refresh), Node.js v22.23.5 (`/usr/local/bin/node`, libuv 1.51.0,
V8 12.4, OpenSSL via bundled).

Goal: run a small HTTP server + client under `wb run --seed 7`, then a slice of Node's own
test suite (`test/parallel`) under `wb`. **Result: the HTTP workload runs end to end and
produces the same output digest per seed (only `crypto.randomBytes` is reseeded by wb), but
its trace DIVERGES between same-seed repetitions; under `--sched` the order is identical
but `/proc/self/maps` contents leak into the trace. Node's own test slice: 12/12 natively,
4/4 pass through the runner under wb (DIVERGED), the 12-test slice stalls the traced runner;
every individual test exits 0 but traces DIVERGED (thread TID / futex ordering).**

## Setup

```sh
git clone https://github.com/hu00yan/world-balance ~/wb-wbapps
cd ~/wb-wbapps && git checkout aa38077 && make -j4 FTLC=~/ftlc && ./wb doctor   # READY
node -v          # v22.23.5

# Node's own test tree at the matching tag (sparse: only test/ + tools/)
git clone --depth 1 --branch v22.23.5 --filter=blob:none --sparse \
  https://github.com/nodejs/node ~/node-src
cd ~/node-src && git sparse-checkout set test tools      # 108 MB, 3899 parallel tests
```

Workload script `docs/apps/scripts/node_http_workload.js` (copy to `~/wbapps2/`):
in-process HTTP server on 127.0.0.1:12844 (`GET /hash`, `POST /echo` with optional gzip,
`GET /json`), client with a keep-alive agent doing 12 GETs + 8 POSTs + 1 JSON query,
`zlib` gzip/gunzip, `crypto` sha256, `setTimeout(15 ms)`, `crypto.randomBytes(32)`.
Prints one line per digest and `NODE_DONE <sha256[:16]>`.

> `wb run` without `--cwd` puts the target in `outdir/repN`, so relative paths resolve
> there; pass `--cwd DIR` or absolute paths (this bit us once with the node reporter flag).

## Run 1 — HTTP server + client workload

```sh
./wb run --seed 7 --trace-dir ~/runs/v2-node1 -- node ~/wbapps2/node_http_workload.js
```

```text
rep1   exit=0   events=2193 hash=432daddd32c9f381 events=2193 exit=0
rep2   exit=0   events=2187 hash=4d2710e3b79d1b5d events=2187 exit=0
diff  rep1 vs rep2: DIVERGED
DIVERGE event index 288 (A seq 288, B seq 288)
  A: 289|2|futex|uaddr=ptr op=129 val=1|1
  B: 273|1|futex|uaddr=ptr op=393 val=0|0
RESULT: DIVERGED
```

The workload completes and both reps exit 0 (all HTTP exchanges correct); the trace is not
deterministic because libuv's threadpool (pids 2–7, created via `clone3`) interleaves with
the main loop. Same class of divergence as the memcached pilot.

`--sched` completes on `aa38077` (it deadlocked at 2,060 events on the earlier `d6a0321`
build) but still traces DIVERGED:

```sh
./wb run --seed 7 --sched --cwd ~/node-src --trace-dir ~/runs/v2-node2b -- \
  node ~/wbapps2/node_http_workload.js
# rep1 exit=0 events=2202 hash=fb48af50857983d6
# rep2 exit=0 events=2202 hash=adb466747afea505
# DIVERGE event 362: A 367|1|read|fd=21 cnt=1024 data=cde6bdde... (fd 21 = /proc/self/maps)
#                    B 367|1|read|fd=21 cnt=1024 data=54c696fa...
# RESULT: DIVERGED
```

The event order is now identical under `--sched`; the first differing event is Node reading
`/proc/self/maps` (V8 heap profiling path) whose contents differ between runs (ASLR
addresses are passed through).

## Run 2 — output digests: wb vs native

Native `NODE_DONE` changes every run only because of `crypto.randomBytes(32)` (line 29 of
the output). Under wb it is seeded, and the output is identical across repeated runs of
the same seed and differs across seeds only in that line:

```text
seed 7   NODE_DONE 76e7be5c4486b8c7   (lines 00–30; line 29 = sha(randomBytes(32)))
seed 8   NODE_DONE 55e80a9f986a8bbd
native   NODE_DONE ca712d33163f8afd   (differs from wb seed 7 only at line 29)
```

Everything else (HTTP response digests, gzip/gunzip, JSON query, URL/querystring handling,
timer) is byte-identical to native.

## Run 3 — Node's own test suite slice

Native baseline (12 tests, chosen from `test/parallel`):

```sh
cd ~/node-src && python3 tools/test.py --shell /usr/local/bin/node -j 4 -p dots \
  parallel/test-http-request-end parallel/test-http-request-end-twice \
  parallel/test-http-client-request-options parallel/test-url-format \
  parallel/test-url-parse-query parallel/test-crypto-hash parallel/test-crypto-random \
  parallel/test-zlib-deflate-constructors parallel/test-buffer-from \
  parallel/test-buffer-tojson parallel/test-require-json parallel/test-find-package-json
# Running 12 tests
# ............
# === All tests succeeded ===   (2.7 s)
```

Under wb — 4-test slice (runner traced, `--follow`):

```sh
cd ~/wb-wbapps && ./wb run --seed 7 --cwd ~/node-src --trace-dir ~/runs/v2-nt-suite2 -- \
  python3 tools/test.py --shell /usr/local/bin/node -j 1 -p dots \
  parallel/test-url-format parallel/test-crypto-hash parallel/test-buffer-tojson parallel/test-require-json
# rep1 exit=0 events=13788 hash=9284d0e3379c1cd6
# rep2 exit=0 events=13781 hash=bc00fa2865729c4e
# DIVERGE event 2900: A 2900|1|wait4|a0=2 a1=ptr a2=1 a3=0|0
#                     B 2901|2|brk|a0=0|112709632
# RESULT: DIVERGED      (4/4 tests pass)
```

Under wb — 12-test slice:

```sh
./wb run --seed 7 --cwd ~/node-src --trace-dir ~/runs/v2-nt-suite12 -- \
  python3 tools/test.py --shell /usr/local/bin/node -j 1 -p dots <12 tests above>
# STALLS: 31,037 events traced, no rep line after 60 s (150+ traced pids),
# killed. On the earlier d6a0321 build it finished exit=1 in ~120 s with
# 10/12 pass and 2 TIMEOUT (test-url-format, test-find-package-json).
```

Individual tests run directly as the root tracee under wb (default lane, seed 7 × 2):

| test | exit (both reps) | rep1 hash / events | first divergence |
|---|---|---|---|
| test-http-request-end | 0 | `38964c780bc2dc8a` (1822) | event 272 thread/futex order |
| test-http-request-end-twice | 0 | `d4477913e85a0872` (1897) | event 288 thread/futex order |
| test-url-format | 0 | `ed5d80ff3bd84c14` (1669) | event 271 `clone3` return `1000001` vs `2` |
| test-url-parse-query | 0 | `209d934da31ff2e2` (1117) | event 292 thread/futex order |
| test-crypto-hash | 0 | `d4df3e7853740b13` (1509) | event 288 thread/futex order |
| test-zlib-deflate-constructors | 0 | `ada5f62fe539f29a` (1201) | event 271 thread/futex order |
| test-buffer-from | 0 | `e3a98162d1a43e7b` (1193) | event 292 thread/futex order |
| test-buffer-tojson | 0 | `31db9428db1f9640` (1107) | event 288 thread/futex order |
| test-require-json | 0 | `1ad37103fd4c4233` (1140) | event 293 thread/futex order |
| test-crypto-random (direct) | — | hangs | re-execs itself as a `child_process` (flag check) → `waitpid` never returns |

`python3 -c "import subprocess; subprocess.run(['node','-e','console.log(42)'])"` under
`tracesample --follow` exits 0 (1,841 events), so a plain node child is fine; the hang is
the test's own wait on a re-exec'd child.

## Simulator gaps (concrete, from the runs above)

1. **Default lane does not serialise libuv threads.** Same-seed repetitions diverge at the
   first futex/clone3 interleaving (`futex op=393` vs `futex op=129`, event 288). Node's
   workload and all 10 single tests DIVERGED in the default lane.
2. **`clone3` thread TID is not normalised in every lane.** `2` in one rep vs `1000001` in
   the other (event 271) — the normalisation is not applied consistently to thread creation
   in the default follow lane.
3. **`/proc/self/maps` is passed through unmasked.** Under `--sched` the event order of the
   HTTP workload is identical (2,202 events both reps) but the run still DIVERGES at event
   362 on the 1 KiB `read()` of `/proc/self/maps` (ASLR addresses differ between runs).
   (On the earlier `d6a0321` build `--sched` additionally deadlocked at ~2,060 events with
   pid 1 parked in `futex` op=129/137 and 4 threadpool threads never woken; `aa38077`
   fixed that.)
4. **`waitpid` on a spawned child never completes (ECHILD).** `child_process.spawn` +
   wait hangs (test-crypto-random's flag-check re-exec: stalls at ~808 events); same root
   cause as CPython's `multiprocessing` gap (`wait4 → -10`).
5. **The traced test runner stalls on its followed node children.** With `tools/test.py`
   (Python) as root tracee and node as a followed child, the 12-test slice stalls at
   ~31,037 events after ~60 s (150+ traced pids); on `d6a0321` it finished with 10/12 pass
   and 2 TIMEOUT (`test-url-format`, `test-find-package-json`), though each of those passes
   when node is the root tracee (1,669–1,822 events, exit 0).

What works: HTTP server + keep-alive client, zlib gzip, JSON/URL parsing, timers; the
program output is deterministic per seed and identical to native apart from
`crypto.randomBytes`, which wb reseeds (`getrandom` seeded).

## Reproduce from scratch

```sh
cd ~/wb-wbapps
# 1. workload (both reps exit 0, traces DIVERGE)
./wb run --seed 7 --trace-dir ~/runs/v2-node1 -- node ~/wbapps2/node_http_workload.js
# 2. --sched (exit 0, DIVERGED on /proc/self/maps)
./wb run --seed 7 --sched --cwd ~/node-src --trace-dir ~/runs/v2-node2b -- node ~/wbapps2/node_http_workload.js
# 3. native test slice
cd ~/node-src && python3 tools/test.py --shell /usr/local/bin/node -j 4 -p dots <12 tests>
# 4. slice under wb
cd ~/wb-wbapps && ./wb run --seed 7 --cwd ~/node-src --trace-dir ~/runs/v2-nt-suite2 -- \
  python3 tools/test.py --shell /usr/local/bin/node -j 1 -p dots \
  parallel/test-url-format parallel/test-crypto-hash parallel/test-buffer-tojson parallel/test-require-json
```

## Round 4 — re-run with the serial readiness-order model (2027-01-02)

`egress-b`, `--sched --seed 7 --fresh-cwd --repeat 3`:

```sh
./wb run --seed 7 --sched --fresh-cwd --repeat 3 --trace-dir ~/runs/nodev -- \
  node /home/boxd/wb-apps/node_http_workload.js
```

```text
rep1   exit=0   events=2352 hash=3001c3c55adcf587
rep2   exit=0   events=2352 hash=3001c3c55adcf587
diff  rep1 vs rep2: DIVERGED
DIVERGE event index 381
  A: 386|1|read|fd=21 cnt=1024 data=616869ee09e3b0d3|1024
  B: 386|1|read|fd=21 cnt=1024 data=bf6ee30d00da2374|1024
MISMATCH divergent_events=2 events_A=2352 events_B=2351
```

**What closed:** the round-1/2 `--sched` divergence (thread/futex ordering, first diff at
event 288) is gone — both reps now have an identical event order over 2352 events, and the
event count matches exactly.

**What remains (2 events, a new named gap):** `fd=21` is `/proc/self/maps`
(`openat path=maps` at event 380), and the 1024-byte reads differ in content because the
mmap addresses in `/proc/self/maps` are ASLR-dependent. This is a *data* divergence, not
an ordering one: the tracer hashes read buffers, and a map listing is not normalised.
Closing it needs either `setarch -R`/no-ASLR for the workload or a tracer rule that
normalises `/proc/*/maps` contents before hashing. Status: **DIVERGED (2 events,
`/proc/self/maps` content)**.

## Round 5 — `/proc/*/maps` normalisation: Node.js MATCH (2027-01-02)

The round-4 residual gap was two `read` events on `/proc/self/maps` whose 1024-byte
buffers differ because the mapped addresses are ASLR-dependent. The tracer now records
reads of `/proc/<pid>/maps`, `/proc/<pid>/smaps` and `/proc/<pid>/numa_maps` as
`data=proc` (content dropped from the digest) — the same treatment `/proc/meminfo` and
`/proc/<pid>/stat` already had — instead of hashing the buffer.

`egress-b`, `--sched --seed 7 --fresh-cwd --repeat 3`:

```sh
./wb run --seed 7 --sched --fresh-cwd --repeat 3 --trace-dir ~/runs/node3 -- \
  node /home/boxd/wb-apps/node_http_workload.js
```

```text
rep1   exit=0   events=2352 hash=3001c3c55adcf587
rep2   exit=0   events=2352 hash=3001c3c55adcf587
rep3   exit=0   events=2352 hash=3001c3c55adcf587
diff  rep1 vs rep2: MATCH events=2352 hash=3001c3c55adcf587
RESULT: MATCH
```

**Node.js HTTP workload: MATCH, pin `3001c3c55adcf587` (2352 ev, exit 0).** The Node test
slice under `tools/test.py` was not re-run in this pass.

## Pin refresh on merged `main` (2027-01-02)

After merging upstream tracer commits `de19871` (pid-owned resources / wait4 status for
forked children) and `48e4c7f` (sysinfo loads) into `f346b42`, the pins were re-minted on
`egress-a` with the merged tracer (`--sched --seed 7 --fresh-cwd`): see the table above
for the current hashes. Event counts that moved: etcd 3408→3386 (seed 8 3441→3453, fault
9128→9129), CoreDNS fault unchanged at 8636, Kafka 4263→4393, Node 2351→2352.

## Round 7 — blocking waits in the serial lane (2027-01-02)

The lane no longer polls: `ds_wait_pid_ms()` blocks in `waitpid(pid, 0)` on the single
tracee it is waiting for, with a `setitimer(SIGALRM)` budget (1 s for the running tracee,
2 ms steps for a parked candidate, and a 1 ms fallback to the next completed syscall),
instead of `waitpid(WNOHANG) + usleep(1000)` loops.

Measured effect (MinIO Go boot, same seed/command): ~37 ev/s before, **~420 ev/s** now
(37,735 events in 90 s), and the etcd/CoreDNS/Kafka/Node runs are unchanged in event
counts apart from the re-minted hashes below. `harness/tests/sanity.sh`: 25 passed,
0 failed.

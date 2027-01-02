# RabbitMQ under world-balance

Measured 2027-01-01 on egress-b (Ubuntu 24.04.5, Linux 6.18.0-boxd6 x86_64, 8 vCPU),
`rabbitmq-server 3.12.1-1ubuntu1.7` (Erlang/OTP 25, erts 13.2.2.5), `pika 1.5.2`.
World-balance `main` `eb35d11`, built on the box with `ftlc 0.5.11`.

## 1. Install

```sh
sudo apt-get install -y rabbitmq-server          # 3.12.1, pulls erlang-base 25.3.2.8
sudo apt-get install -y erlang-common-test erlang-eunit erlang-dev   # only for the CT suites (§4)
pip3 install --user --break-system-packages pika
sudo systemctl stop rabbitmq-server              # the distro service holds 5672 / epmd 4369
```

The distro unit runs a broker as `rabbitmq`; the pilot starts its own isolated node
(`RABBITMQ_NODENAME=wb@localhost`, own `mnesia`/`log` dirs under the run cwd, own AMQP
and distribution ports) and leaves the system one stopped.

## 2. Native workload

Driver: [`apps/rabbitmq/rabbitmq_driver.py`](../../apps/rabbitmq/rabbitmq_driver.py).
It starts `/usr/sbin/rabbitmq-server` with `RABBITMQ_NODE_PORT=<port>`,
`RABBITMQ_DIST_PORT=<port+10000>`, `RABBITMQ_MNESIA_BASE`/`RABBITMQ_LOG_BASE`/
`RABBITMQ_PID_FILE` under the cwd, `HOME=<cwd>`, `RABBITMQ_SERVER_ADDITIONAL_ERL_ARGS="+S 1:1"`
(one BEAM scheduler), and a `rabbitmq.conf` with `vm_memory_calculation_strategy = allocated`
(see §5.1). Then it waits for the AMQP port and, over pika:

* declares queue `wbq`, publishes `msg-0..msg-3`, `basic_get` + ack each;
* declares topic exchange `wbex`, binds `wbq.topic` on `a.*`, publishes `routed-1`, gets it;
* stops the node (`SIGTERM` to the process group) and prints `rabbitmq_replies=N exit=R`.

Native run (broker + publish/consume, all five replies):

```
$ python3 apps/rabbitmq/rabbitmq_driver.py 5679
GET 0 msg-0
GET 1 msg-1
GET 2 msg-2
GET 3 msg-3
TOPIC routed-1
rabbitmq_replies=5 exit=-15          # real 3.6 s wall (broker boot ~3 s)
```

## 3. RabbitMQ under wb

```sh
cd ~/wb-rmq
./wb run --seed 7 --fresh-cwd -- python3 /home/boxd/wb-apps/rabbitmq_driver.py 5680
```

The runs below use the plain lane (it follows the broker's threads); `--sched` was not
run for the broker because the BEAM spawns 20+ threads at boot.

| run | result | hashes / notes |
|---|---|---|
| plain, seed 7, first attempt | **DIVERGED** at event 4598 | A `4597\|2\|execve\|path=rabbitmq-server\|0` vs B `4599\|1\|close\|fd=6\|0`; rep1 12,733 ev `43c5c467009fbf24` exit 1, rep2 712,851 ev `f22077ede08bf3cf` exit 1 |
| plain, seed 7, with `vm_memory_calculation_strategy = allocated` | **DIVERGED** at the same event | rep1 41,888 ev `94deab71bf88caff` exit 3 (`BROKER_TIMEOUT`), rep2 ran past 824k ev with the broker listening on 5680 |

The broker never carried the flow to completion under wb in this session. What the runs
did show:

* The broker script and the traced python client interleave differently run to run
  (first divergence at event 4598, before the BEAM starts): in the rep1 of each pair the
  `rabbitmq-server` shell script exits early (49-byte message on stdout, no `mnesia`/`log`
  dir created), so the client polls to its timeout.
* In the rep that does boot, the broker comes up (BEAM listening on AMQP 5680 and
  distribution 15680, `mnesia/wb@localhost` populated), but it costs ~800k traced events
  and several minutes of wall time; the python client's connect loop is virtual-time
  paced and gives up long before the port opens (4,000 attempts × 0.25 s = 1000 virt-s
  against a boot that needs ~800k events).
* With the default memory strategy the broker aborted instead of booting (§5.1).

### 3.1 Fault injection (`disk.errno`)

```sh
cd ~/wb-rmq
./wb seed new --seed 7 --disk-errno EIO@1,write,count=1 --out ~/wb-apps/rmq_fault.seed
#   bfe5c7f6cd1bc979   disk.errno at=1 errno=EIO ops=write count=1
./wb run --seedfile ~/wb-apps/rmq_fault.seed --fresh-cwd -- python3 ~/wb-apps/rabbitmq_driver.py 5680
#   rep1 exit=1 events=7561 hash=ee9dbef21ed6d265
#   rep2 exit=1 events=7561 hash=ee9dbef21ed6d265
#   diff  rep1 vs rep2: MATCH events=7561 hash=ee9dbef21ed6d265 exit_A=1 exit_B=1
#   RESULT: FAILED — traces match but target exit=1 is non-zero (pass --expect-exit 1 to accept)
```

The fault lands on the driver's first file write (the `.erlang.cookie` it creates in the
cwd) and is identical in both reps:

```
4519|1|write|fd=4 cnt=8 data=5f6f36f82802274a FAULT=disk_errno|-5
```

The driver raises `OSError: [Errno 5] Input/output error` on `open(cookie, "w")` and exits
1. Same-seed pair: **MATCH** (7561 events, `ee9dbef21ed6d265`); with `--expect-exit 1`
the run is a clean PASS. This is the deterministic end of the pilot: the fault-firing run
reproduces bit-for-bit, while the full broker run (§3) does not.

## 4. Upstream test suite (RabbitMQ `deps/rabbit/test/unit_*_SUITE.erl`, v3.12.1)

The 3.12 monorepo is built with Bazel; the unit CT suites can be compiled and run against
the installed broker's plugin ebins without a source build:

```sh
git clone -q --depth 1 --branch v3.12.1 https://github.com/rabbitmq/rabbitmq-server ~/rmq-src
PA=$(for d in /usr/lib/rabbitmq/lib/rabbitmq_server-3.12.1/plugins/*/ebin; do echo -n "-pa $d "; done)
erlc $PA -I ~/rmq-src/deps/rabbit/include -I ~/rmq-src/deps/rabbit_common/include \
     -o /tmp/rct ~/rmq-src/deps/rabbit/test/unit_collections_SUITE.erl
erl -noshell -pa /tmp/rct $PA -eval \
  'R = ct:run_test([{suite, unit_collections_SUITE},{dir,"/tmp/rct"},{logdir,"/tmp/rct/logs"},{auto_compile,false}]), io:format("RESULT ~p~n",[R]), halt().'
#   TEST COMPLETE, 3 ok, 0 failed of 3 test cases   RESULT {3,0,{0,0}}
```

All 28 `unit_*_SUITE.erl` files were compiled against the installed broker; 27 compile
(one, `unit_access_control_credential_validation_SUITE`, does not). Native results over
the 27 compiled suites:

| | suites | cases |
|---|---|---|
| passed | 27 (after compiling the `dummy_supervisor2` helper, which `unit_supervisor2_SUITE` needs) | **28 ok / 0 failed** |
| skipped | — | 67 |

The 67 skipped cases are the suites whose cases need a running broker / `rabbit_ct_helpers`
(`unit_access_control_SUITE` 9, `unit_policy_validators_SUITE` 14, `unit_gm_SUITE` 7,
`unit_config_value_encryption_SUITE` 6, `unit_file_handle_cache_SUITE` 6, …); the ones that
run standalone (`unit_amqp091_content_framing_SUITE` 8, `unit_queue_consumers_SUITE` 4,
`unit_collections_SUITE` 3, `unit_pg_local_SUITE` 3, `unit_classic_mirrored_queue_sync_throttling_SUITE` 3,
`unit_operator_policy_SUITE` 2, `unit_supervisor2_SUITE` 2, `unit_classic_mirrored_queue_throughput_SUITE` 1,
`unit_plugin_directories_SUITE` 1, `unit_priority_queue_SUITE` 1) all pass.

**Under wb**: the same `erl -noshell ... ct:run_test(...)` command for
`unit_collections_SUITE` ran in the plain lane:

```
./wb run --seed 7 --fresh-cwd -- /tmp/rct_run_one.sh unit_collections_SUITE
rep1   exit=0   events=270776 hash=93254db2578d1f05   TEST COMPLETE, 3 ok, 0 failed
rep2   exit=0   events=240431 hash=2ba5d7f6cda6d7d7   TEST COMPLETE, 3 ok, 0 failed
RESULT: DIVERGED
DIVERGE event index 54: A 54|1|clone|...|2   B 54|1|clone|...|1000001
```

The suite passes identically in both reps (3/3 both times) but the trace diverges at event
54: `clone` returns the thread ordinal in one rep and `1000001` (the tracer's thread map
overflow) in the other — the same Go/Erlang thread-start ordering gap seen in the
TiDB/DuckDB pilots.

## 5. Simulator gaps found

1. **`/proc/<os:getpid()>/statm` with a virtualised PID** — `vm_memory_monitor` (RSS memory
   strategy, the default) formats `io_lib:format("/proc/~ts/statm", [os:getpid()])`, and
   `getpid` is virtualised to the tracee ordinal (e.g. `3`), so the open returns
   `ENOENT` and the broker aborts:
   `{application_start_failure,rabbit,{{error,{{shutdown,{failed_to_start_child,rabbit_memory_monitor,{{badmatch,{error,enoent}},[{vm_memory_monitor,read_proc_file,1,...`}.
   The trace shows `openat|dirfd=4294967196 path=statm flags=0|-2`. Workaround used here:
   `vm_memory_calculation_strategy = allocated` in `rabbitmq.conf` (uses
   `recon_alloc:memory(allocated)`, no `/proc` read). A proper fix is for the tracer to
   translate `/proc/<virtual-pid>/...` back to the real PID, as it already does for
   `wait4`/`waitid` PIDs.
2. **Multithreaded process start interleaving** — two runs of the same seed differ in the
   order the shell script, its helper subprocesses and the python client are scheduled
   (first divergence at event 4598, `execve` vs `close`). The plain lane follows threads
   but does not schedule them deterministically; `--sched` parks on the first
   `epoll_wait` of the BEAM's timer thread.
3. **Virtual-time pacing of poll loops** — a client polling `connect()` + `sleep(0.25)`
   burns its whole timeout in virtual time (4,000 attempts = 1,000 virt-s) while the
   broker's boot (≈800k traced events) has not opened the port yet; the driver has to be
   attempt-counted, not clock-counted.
4. **Scale of a BEAM boot under ptrace** — ~800k events and several minutes of wall time
   for an idle broker start under the plain lane.

## Round 4 — re-run with the serial readiness-order model (2027-01-02)

`egress-b`, `--sched --seed 7 --fresh-cwd --repeat 1`:

```sh
./wb run --seed 7 --sched --fresh-cwd --repeat 1 --trace-dir ~/runs/rmqdbg3 -- \
  python3 /home/boxd/wb-apps/rabbitmq_driver.py 5680
```

Two findings, both recorded:

1. **Deadlock at event 5841 (`exit 137`)** — the new submit-order rule waited for the
   oldest outstanding syscall, which was the driver's `wait4` on the (stopped) Erlang node
   (seq 5844), while the driver's own `poll` (seq 5851) had completed. Named gap in the
   rule: a blocking wait on a stopped tracee can hold the head of the queue forever.
   Fixed in the tracer with a 200 ms fallback that then services the next completed
   syscall in submit order (this is why the etcd/CoreDNS pins were re-minted in round 4).
2. **After the fallback: no deadlock, but a live-lock.** The BEAM scheduler thread loops on
   `epoll_wait epfd=4 maxevents=512 timeout=4294967295 (-1) | 0` — 10,500+ events in 100 s
   with `-1` (infinite) timeouts returning 0 immediately. That is an Erlang runtime
   interaction with the serial lane, the same class as the MinIO Go spin, not an ordering
   gap.

Status: **DIVERGED / no progress (BEAM epoll spin), no pin.** The `--repeat 2` form also
hangs after rep1 writes `sched.deadlock` (the wb process does not return).

## Round 5 — idle-jump gate: BEAM no longer live-locks, still does not come up (2027-01-02)

With the far-deadline gate (see minio.md round 5) the BEAM `epoll_wait(-1)` loop no
longer spins: the trace advances to ~40k events over ~2 minutes and the virtual clock
stays near real work (ts≈1700000348 after 15 min of wall time, was hours). The driver
keeps retrying `connect` (EINPROGRESS) and the run does not get the Erlang node to listen
within the budget, and does not reach `sched.deadlock` either (no deadlock note in the
trace). Status: **no pin — Erlang boot under the serial lane is very slow; no longer a
live-lock.**

## Round 6 — long-event-budget run to readiness (2027-01-02)

`egress-b`, `--sched --seed 7 --fresh-cwd --repeat 2`, 10 h budget

| run | wall | events reached (rep1) | outcome |
|---|---|---|---|
| 2 h timeout | 2 h | 382,865 | no AMQP listen; driver still retrying `connect` |
| 10 h budget | 4 h 36 min | 720,868 | same; stopped for the egress-b shutdown (trace kept at `~/runs/rmqBIG2`) |

The BEAM node is actively working (read/write/timerfd/futex across ~30 tracees), no
deadlock note, no spin — but it does not get to `listen` in 4.5 h. **No pin.**

Same wall-time analysis as MinIO: the tracer is not the cost, the scheduler's 1 ms
`usleep` poll loop is (~44 events/s here vs ~43 µs/event of tracer work). A blocking
`waitpid` on the single candidate plus a bounded far-deadline gate is the fix to make
these runs tractable.

## Round 7 — blocking waits, RabbitMQ not re-runnable on egress-a (2027-01-02)

The round-7 lane change (blocking `waitpid` + `SIGALRM` budget, see etcd.md) is in; the
RabbitMQ pilot could not be re-run in this pass because `rabbitmq-server` was installed on
`egress-b`, which was stopped for Tenghu's consolidation onto `egress-a`, and `egress-a`
has no `rabbitmq-server` package. Next step for that pin: install it on `egress-a`
(`sudo apt-get install -y rabbitmq-server`, plus `pika` for the driver) and run the same
`--sched --seed 7 --fresh-cwd --repeat 2` command.

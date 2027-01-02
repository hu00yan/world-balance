# Kafka under world-balance (2027-01-01)

Application pilot for the v1.0 acceptance bar: install the standard Apache Kafka
distribution on Linux, run a real broker + producer/consumer flow, attempt the same flow
under world-balance on both determinism routes available here, run the multi-node cluster
path, and record what breaks — honestly, because the JVM is the hardest target this
harness has seen.

Machine: `egress-a` (x86_64, 8 vCPU, KVM), FTLC `0.4.22 (x64-linux)`. First measurements
were on `8cf9925`; a post-fix re-measure was taken on `origin/main` `105f9bc` (tracer fixes
`c578e21`, `87c7f14`, `99c1250`) — both below.

## Versions / install

| component | version |
|---|---|
| JDK | Temurin **21.0.13.1+2** LTS (`jdk-x64-linux` tarball) |
| Kafka | **3.9.1** (`kafka_2.13-3.9.1.tgz`), KRaft mode (no ZooKeeper) |

```sh
python3 - <<'EOF'
import urllib.request
def dl(url, out):
    r = urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "wb"}), timeout=600)
    open(out, "wb").write(r.read())
dl("https://api.adoptium.net/v3/binary/latest/21/ga/linux/x64/jdk/hotspot/normal/eclipse", "/home/boxd/apps/jdk.tgz")
dl("https://archive.apache.org/dist/kafka/3.9.1/kafka_2.13-3.9.1.tgz", "/home/boxd/apps/kafka.tgz")
EOF
tar xzf /home/boxd/apps/jdk.tgz -C /home/boxd/apps/jdk --strip-components=1
tar xzf /home/boxd/apps/kafka.tgz -C /home/boxd/apps/kafka --strip-components=1
```

## 1. Real workload, standard single-node KRaft deployment (native: works)

Config: stock `config/kraft/server.properties` with `log.dirs=/home/boxd/apps/kafka-data/logs`
(combined `broker,controller` role, node.id 1, listeners `PLAINTEXT://:9092`,
`CONTROLLER://:9093`).

```sh
export JAVA_HOME=/home/boxd/apps/jdk PATH=/home/boxd/apps/jdk/bin:$PATH
cd /home/boxd/apps/kafka
CID=$(bin/kafka-storage.sh random-uuid)                 # e.g. wXADpqwKQCSr8YwexeyMFQ
bin/kafka-storage.sh format -t "$CID" -c /home/boxd/apps/kafka-server.properties
bin/kafka-server-start.sh -daemon /home/boxd/apps/kafka-server.properties
sleep 8
bin/kafka-topics.sh --bootstrap-server 127.0.0.1:9092 --create --topic wbtest --partitions 1 --replication-factor 1
printf 'alpha\nbeta\ngamma\ndelta\n' | bin/kafka-console-producer.sh --bootstrap-server 127.0.0.1:9092 --topic wbtest
bin/kafka-console-consumer.sh --bootstrap-server 127.0.0.1:9092 --topic wbtest --from-beginning --max-messages 4
bin/kafka-topics.sh --bootstrap-server 127.0.0.1:9092 --describe --topic wbtest
```

Observed: `Created topic wbtest.`; consumer printed `alpha beta gamma delta` (`Processed a
total of 4 messages`); describe showed `Partition: 0 Leader: 1 Replicas: 1 Isr: 1`.

## 2. Under world-balance — deterministic route (ptrace) FAILS, with witnesses

### 2.1 Without `--sched`: the JVM barely shows in the trace, then diverges on `clone3`

```sh
cd /home/boxd/wbapps
export JAVA_HOME=/home/boxd/apps/jdk
./wb run --seed 7 -- $JAVA_HOME/bin/java -version
```

```
MISMATCH divergent_events=2 events_A=130 events_B=130 hash_A=8ca83158232b366d hash_B=053220d81b626c6d
  A: 128|clone3|a0=ptr a1=58 a2=ptr a3=8|21191
  B: 128|clone3|a0=ptr a1=58 a2=ptr a3=8|21223
RESULT: DIVERGED
```

The trace has only **130 events**: without `--sched` the tracer does not follow threads,
so only the JVM launcher's main thread is recorded; the child thread does the real work
untraced. The only divergence is the **`clone3` return value (kernel TID)** — the tracee
ordinal virtualisation covers `clone`/`gettid`/`getpid` but not `sys_clone3`.

### 2.2 With `--sched`: full thread tracing, then `/proc/stat` leaks

```sh
./wb run --seed 7 --sched -- $JAVA_HOME/bin/java -version
```

```
rep1   exit=0   events=4277 hash=60b5f23bdbd72f0f
rep2   exit=0   events=4277 hash=fa730eb29f70c14b
DIVERGE event index 144 (A seq 144, B seq 144)
  A: 145|2|read|fd=4 cnt=1024 data=aac79ec2cf42ee33|1024
  B: 145|2|read|fd=4 cnt=1024 data=8e08035845c69555|1024
MISMATCH divergent_events=40 events_A=4277 events_B=4277
RESULT: DIVERGED
```

Event 139-145 is `openat path=possible` (`/sys/devices/system/cpu/possible`), then
`openat path=stat` (`/proc/stat`) and a 1024-byte `read` — the content differs between
repetitions because `/proc/stat` is host CPU accounting. The tracer virtualises clock and
`getrandom(2)` but **passes `/proc` and `/sys` reads through unmodified**; a JVM reads
them during startup (processor count, cpu time). 40 of 4277 events diverged.

### 2.3 Kafka tooling under the harness stalls

```sh
./wb run --seed 7 --sched -- /home/boxd/apps/kafka/bin/kafka-storage.sh random-uuid
```

No result inside a 120 s timeout (the shell → JVM chain under the serial scheduler does
not come back). The 3-node cluster scripts under `wb` were not attempted: a single JVM
`-version` already needs 4,277 traced syscalls and diverges, so the broker cannot reach a
deterministic trace until gaps G1-G4 below are closed.

### 2.4 Fault injection

Not reached: with no same-seed MATCH there is no stable baseline to inject a fault into.
`wb seed new --seed 7 --disk-errno EIO@…` would fire on I/O, but the trace already
diverges before a broker could start. (The equivalent fault path is exercised and passing
in `docs/apps/duckdb.md`.)

## 3. Multi-node / cluster path

`make cluster-test` (Go lockstep engine): passes on egress-a (`internal/node`,
`internal/sim` ok).

`make cluster-raft3-verify` (3 QEMU guests, 3-node HashiCorp Raft, 12 s virtual time,
4 runs, no-fault then leader-kill):

```
RAFT3_MATRIX run=0 cmd_hash=4e543caff6c6ff3f log_hash=9bc848d8f8aa111d state_hash=a8a2ea79068cdb4e killed=0
RAFT3_MATRIX run=1 cmd_hash=4e543caff6c6ff3f log_hash=9bc848d8f8aa111d state_hash=a8a2ea79068cdb4e killed=0
RAFT3_MATRIX run=2 cmd_hash=4e543caff6c6ff3f log_hash=9bc848d8f8aa111d state_hash=a8a2ea79068cdb4e killed=0
RAFT3_MATRIX run=3 cmd_hash=4e543caff6c6ff3f log_hash=0b63caf88d74d71f state_hash=a8a2ea79068cdb4e killed=0
GATED3_MATRIX FAIL
make: *** [Makefile:79: cluster-raft3-verify] Error 1
```

Runs 0-2 match the pinned hashes; **run 3 changed `log_hash` on both reporting nodes
(0b63caf88d74d71f vs 9bc848d8f8aa111d)** while `cmd_hash`/`state_hash` stayed pinned, so
the multi-node Raft matrix is flaky at this run length (~128 s wall). Gap in the cluster
lane, not in Kafka.

Native Kafka multi-node: a 3-node combined broker+controller KRaft config
(`controller.quorum.voters=1@127.0.0.1:19192,2@127.0.0.1:19193,3@127.0.0.1:19194`,
brokers 19091-19093) formatted metadata on all 3 nodes and started all 3 brokers, but
`kafka-topics.sh --create` timed out: `TimeoutException: Timed out waiting for a node
assignment. Call: createTopics`; broker logs show repeated `RaftManager … Graceful
shutdown timed out` / `RaftClient` errors. Not diagnosed further; the single-node KRaft
deployment is the working production shape recorded here.

### 2.5 Post-fix re-measure on `origin/main` `105f9bc` (2027-01-01 09:08 UTC)

After pulling the tracer fixes and `make -j8`:

| run | result on 105f9bc |
|---|---|
| `wb run --seed 7 -- java -version` (no `--sched`) | now follows threads (4297 events), still **DIVERGED** at event 130 (`131|2|rseq` vs `130|2|rseq`, thread start ordering), 3431 divergent events, hashes `358a9ce82eade320` / `b74d3ce15af56d10` |
| `wb run --seed 7 --sched -- java -version` | 4273 events, **DIVERGED** at event 262: `A: 262|2|clock_getres|a0=fff4113e a1=ptr|0` vs `B: … a0=fff4109e …` (35 divergent events, hashes `2c49e9ab5e89a6a8` / `e0bc09758bee02cb`) |

The old first divergences (`/proc/stat` read digest at event 145, `clone3` tid at event 128)
are gone after `c578e21`; the JVM now diverges later on thread-start ordering (`rseq`) and a
`clock_getres` argument that looks like a low-32-bit pointer/uninitialised register value
(reported unnormalised). Still no MATCH, so no fault-injection baseline.

### 2.6 Post-fix re-measure on main `c042eea` — JVM `-version` MATCH

```sh
cd ~/wb-cur
./wb run --seed 7 --sched -- $HOME/apps/jdk/bin/java -version
#   rep1/rep2 exit=0 events=4274 hash=57b24b55edd3296d
#   RESULT: MATCH
```

The hash moved from `f80a7e0785575d46` (measured on `b61a698`) to
`57b24b55edd3296d` after merging the Docker pilot (`86bf99a`) into `c042eea`;
it is stable across repeated runs on that merged main. The event count and MATCH
verdict are unchanged.

Fixes in `8d29ad3` (merged as `b61a698`; `sched_getaffinity` detail from `d28d7a5`):
- **`clock_getres` normalization:** the JVM passes an opaque low-32-bit value as the
  clock id; the trace now records `clk=opaque res=ptr` (unknown ids) instead of the
  per-run address (verified native `strace` shows the same `CLOCK_???` value).
- **`sched_getaffinity` pid normalization:** the JVM passes the real Linux thread id
  (`1c168`, `1c169`, ...); the detail now maps it to the tracee ordinal (`pid=2`, ...).
- **`AT_RANDOM` virtualization:** exec-time auxv bytes are overwritten deterministically
  from the seed/ordinal, closing the `getauxval(AT_RANDOM)` leak (a direct probe now
  MATCHes).

`--sched` remains required for multithreaded JVM startup: without it the follow-mode
non-serial scheduler still races on the first `clone3`/`rseq` ordering (synthetic child
id vs ordinal). The JVM workload is now stable enough to serve as a fault-injection
baseline under `--sched`.

## 4. Upstream test suite

Kafka's upstream suite is JUnit/Gradle (`./gradlew clients:test`, `core:test`,
`raft:test`) and is **not present in the binary distribution**. Running it needs a Kafka
source checkout plus Gradle and its dependency downloads (and a JVM), and every unit test
is itself a multithreaded JVM workload — the same JVM gaps (G1-G4) block wrapping them in
`wb run` today. They were not run; the minimal gap is a built Kafka test source tree
(JDK 21 + Gradle, network) plus the JVM determinism gaps below. The native
producer/consumer flow above is the application-level substitute.

## 5. Concrete simulator gaps (JVM class)

- **G1 — `/proc` and `/sys` pass-through.** `/proc/stat` (and sibling reads: `/proc/meminfo`,
  `/proc/cpuinfo`, `/sys/devices/system/cpu/possible`) vary per run and diverge the trace
  at event 145. Fix shape: a virtual `/proc` for task-prefix traces (deterministic CPU
  count/stat) or ignore listed `/proc` read contents in the trace digest.
- **G2 — `clone3` TID return not virtualised.** `A: 128|clone3|…|21191` vs `|21223`. The
  architecture-correct ordinal mapping exists for `clone`; extend it to `sys_clone3`
  (return value is the child tid on the parent side).
- **G3 — threads are invisible without `--sched`.** `java -version` traced 130 events;
  the JVM's real work (class loading, JIT, GC) happens in threads the tracer does not
  follow. Any multithreaded target needs `--sched`, and the serial scheduler must model
  timed futex waits (`futex op=393`, `FUTEX_WAIT_BITSET|CLOCK_REALTIME`) which it
  currently parks forever (demonstrated on DuckDB 2.0.1 in `docs/apps/duckdb.md`, gap 3).
- **G4 — unseeded RNG sources.** `getrandom(2)` is seeded; `/dev/urandom` reads and
  `/proc`-derived entropy are not (witness: DuckDB `random()` DIVERGED). The JVM uses
  `getrandom` for most entropy but `SecureRandom`/JIT seeds can read `/dev/urandom`.
- **G5 — timed waits and JVM threads under the serial scheduler.** `kafka-storage.sh`
  (shell → JVM) does not finish in 120 s under `--sched`; the same watchdog/park rules
  that deadlocked DuckDB 2.0.1 teardown apply to the JVM's thread pools.
- **G6 — cluster lane flake (root-caused).** `make cluster-raft3-verify` run 3 changed
  `log_hash` while the pinned runs 0-2 stayed stable. The saved failed run
  (`~/wbapps/cluster/out/raft3_fault/run3`) shows nodes 1/2 applying idx 12..23 in
  **term 4** instead of **term 3**, while `cmd_hash`/`state_hash` are unchanged: after the
  leader shutdown the two followers both timed out in the same election, split the vote,
  and held a second election. The trigger is the coordinator's shared-clock gate skew
  (observed per-slice max skew 0.03–1641 ms; Hasicorp Raft default heartbeat/election is
  1 s and leader lease 500 ms): a delayed guest governor lets one follower run far ahead,
  so both followers reach the election timeout together. Fresh egress-a runs: 8/8
  no-fault and 8/8 fault passed, but the skew is host-load dependent; mitigations are
  tighter gating / pinning the QEMU guests to dedicated host CPUs (or a deterministic
  per-node election stagger), not a Raft-config change.

Until G1-G5 are closed, a JVM application (Kafka) gets an honest **DIVERGED**, not a
MATCH: the benchmark for a JVM workload is the per-section witnesses above.

## Round 4 — re-run with the serial readiness-order model (2027-01-02)

JVM smoke under the new tracer, `egress-a`, `--sched --seed 7 --fresh-cwd --repeat 3`:

```sh
./wb run --seed 7 --sched --fresh-cwd --repeat 3 --trace-dir ~/runs/kafkav -- \
  /home/boxd/apps/jdk/bin/java -version
```

```text
rep1   exit=0   events=4389 hash=1923440a3ff7f71a
rep2   exit=0   events=4389 hash=1923440a3ff7f71a
diff  rep1 vs rep2: MATCH events=4389 hash=1923440a3ff7f71a
RESULT: MATCH
```

The round-2 divergence (`DIVERGED at event 262: clock_getres a0=fff4113e vs a0=fff4109e`)
is gone — the JVM `-version` smoke is now deterministic same-seed-twice. Not re-run: the
KRaft broker + producer/consumer flow and `kafka-storage.sh` (each needs a full broker
start under the serial lane, tens of minutes); they still carry the gaps below. So the
honest status is: **JVM smoke MATCH (`1923440a3ff7f71a`), broker flow not re-measured.**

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

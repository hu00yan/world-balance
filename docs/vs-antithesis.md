# world-balance vs Antithesis — a factual technical comparison

Date: 2027-01-01 · world-balance v1.0.0 (`main` f05506e) · Antithesis from its public docs/blog/pricing
as read on 2027-01-01. Everything labelled **(unverified)** was not checked against an independent
source; world-balance numbers are copied from the repo's committed measurements (citations given),
Antithesis numbers are quoted from its own public pages.

---

## 中文摘要（给 Tenghu）

- **机制不同层**：Antithesis 是在自研的确定性 **hypervisor**（Determinator，bhyve 分支）里跑整个系统，虚拟 CPU/时钟/网络/调度都在 VM 层被接管，靠整机快照与回滚做 multiverse 探索，是闭源托管 SaaS（Teams $2,999/月含 2,400 compute hours，超出 $2.50/core-hour）。world-balance 走的是**内核层**：给 Linux 6.12.99 打补丁（vDSO 强行走系统调用、虚拟时钟、种子化 RNG、sched_ext 确定性调度、sleep-skip），在 KVM 上以近原生速度（0.62×）跑未修改二进制；另有用户态 ptrace/seccomp 通道和单 vCPU QEMU TCG 快照/时间旅行；开源。
- **证明 vs 测试**：world-balance v1.0 有一层机器检查的证明——Lean 4（零 `sorry`）+ 10 个 CBMC 精化 harness（238 条断言），证的是**效应表模型、seed 语法/哈希、五个 oracle 判定器、时钟/RNG/调度契约、故障选择、快照模型、跨架构 parity、Chaos Mesh 编译器全函数**等确定性契约；但 kernel/BPF 字节码本体与 ptrace 实现仍只是测量（N-1…N-8 等开放）。Antithesis 不宣称任何形式化证明，它的保证来自"盒子内一切确定"的工程实现 + 在 multiverse 上跑性质断言：**证明的是我们自己的确定性/回滚/分支契约，不是用户程序的正确性；Antithesis 给的是被探索到的时间线里性质成立**。两者是互补的推理方式，不能互相替代。
- **实测证据（世界平衡侧）**：3 节点真实 HashiCorp Raft 默认配置 4/4 命中同一组 hash（无故障 / k8 崩溃 / multiverse A/B 分支各自等于基线，Mac 上 337.3 s）；内核通道 A4 100/100、多线程 100/100、arm64 同 hash；QEMU 快照 `H_record==H0==H1==H2`、4 节点树 4/4；11 个真实应用试点（K8s/TiDB 原生集群/SQLite/PostgreSQL/Redis/nginx/Envoy 内核通道等 MATCH，但 memcached/Kafka/Node.js/DuckDB 部分 DIVERGED，上游测试套件大多未跑完）。
- **明显落后**：没有托管产品/UI/triage 报告/因果分析/时间旅行调试界面；内核通道要自己编内核和打补丁的 QEMU，不是一条命令；多节点只有 lockstep 原型（真实 3 节点 Raft 可以，TiDB lockstep 失败），网络故障停在 syscall 边界、无包级 TCP/分区模型；探索是小规模站点级 COV 反馈，没有 Antithesis 的引导式搜索与 ham 规模；没有付费客户与外部采用证据。
- **本质差异**：内核级确定性（近原生、可跑整机 Linux、x86+arm64）vs VM 级确定性（可控性最强、单机内掌控一切）；Lean+CBMC 机器证明 vs 纯测试搜索；开源 vs 闭源 SaaS；故障锚点是系统调用序号 `at=` vs 模拟层（网络包、节点 CPU 份额、线程暂停）。
- **未验证**：Antithesis 的"一次运行几十万条时间线""RL 引导""完美复现"等是其公开口径，我们没有独立复测；我方部分数字（kernel/arm64/cluster）来自各 lane 的提交结果，v1.0 验收刷新只重跑了 proof gate / sanity / demo（见 `docs/acceptance-v1.0.md`）。

---

## 1. What each side actually does (mechanism)

### 1.1 Antithesis

Source: `antithesis.com/docs/introduction/how_antithesis_works/`,
`antithesis.com/docs/configuration/the_antithesis_environment/`,
`antithesis.com/blog/deterministic_hypervisor/`, `antithesis.com/docs/reference/fault_types/`,
`antithesis.com/pricing/` (all read 2027-01-01).

- **Deterministic hypervisor ("the Determinator")**, a fork of FreeBSD's bhyve: a VM that emulates a
  deterministic computer. A simulated Intel Skylake-class x86-64 CPU; guest TSC/HPET/etc. return a
  hypervisor-computed virtual time; the hypervisor "enforces determinism on everything within the box
  and at the boundary." Antithesis says it runs on Intel VMX and that nested hardware virtualization
  is not supported.
- **One VM holds a whole containerized system**: your software, dependencies, client and checkers run
  as Docker containers (via `docker-compose`) inside a single VM (10 GB memory, Linux 6.x kernel with
  io_uring; CPU shares divided across containers; no network beyond the simulation).
- **The multiverse**: every event (transaction, injected fault, input randomization) is treated as a
  potential branch point; a run produces "tens (or hundreds) of thousands of alternate universes"
  (unverified vendor claim). Antithesis says an "intelligent guidance component (it uses RL)" drives
  exploration toward new/interesting states; the concrete feedback signal is not public.
- **Fast whole-VM snapshot/restore** with COW-shared memory and page dedup is the mechanism that
  makes "time travel" and multiverse branching practical; exact engineering details are not published.
- **Fault injection at simulated layers**: network (baseline latency/drop, partitions, clogs, all
  with Stopped/Slowed/Jammed variants), node (CPU throttling, pause, stop/kill + restart), thread
  pausing (requires instrumentation), clock skips, CPU modulation ("strobing").
- **Property-based assertions**: you write properties in the harness; Antithesis scans the multiverse
  and reports where they fail, with triage reports, run view, causality analysis, retention.
- **Managed SaaS**: Teams $2,999/month (2,400 compute hours/month; $2.50 per extra core-hour; 14-day
  trial with 500 hours), Enterprise custom with annual pool and single-tenant option; open-source
  entry points Bombadil and Hegel are listed separately.

### 1.2 world-balance

Source: `README.md`, `docs/spec.md`, `docs/acceptance-v1.0.md`, `docs/apps/README.md`.

- **Kernel-level determinism on real Linux** (the "kernel lane", manually installed): patch Linux
  6.12.99 so the vDSO is forced to the syscall path, the virtual clock lives in the kernel (raw
  tracepoints / `time()` hook), `getrandom`/`/dev/urandom`/`get_random_*` come from a seeded
  per-task SplitMix64 stream, `nanosleep`/`clock_nanosleep` are skipped with virtual time advanced
  (`fmod_ret`), and a `sched_ext` scheduler (FIFO, or SMP seeded buckets) makes dispatch order
  deterministic. Everything else is forwarded to the real Linux kernel, untouched. Runs on KVM
  (x86_64) and on arm64 Linux under QEMU/HVF.
- **Userspace lanes**: ptrace tracer (`wb run`), seccomp user-notif (`fasttrace`), in-process
  (`detsim_trace.h`). Trace = canonical syscall event stream with PID/TID/pointers/cwd/`/proc`
  normalized; trace hash over canonical lines. Fault injection at the **syscall sequence index**
  (`at=`, `until=`, `count=`, `pct=`, `path=`) from a text seed (`detsim-seed v1.1`):
  `disk.errno`, `net.loss`, `net.delay`, `clock.jump`, `proc.kill`, `proc.pause`, `sched.pick`.
  Multithreaded targets need `--sched` (cooperative serial scheduler).
- **VM lane**: patched QEMU 8.2.2 (two patches) with `-icount` + record/replay + `savevm`/`loadvm`
  (single vCPU only), plus the frozen-QMP lockstep coordinator for multi-node runs.
- **Invariant oracle**: five built-in invariants (atomicity, durability, recovery_consistency,
  monotonicity, idempotence) + custom callbacks, and a lightweight exit/output oracle.
- **Exploration**: `wb covloop` mutates the seed event list with site-coverage / behavior-hash
  novelty; no instrumentation-free basic-block coverage.
- **Kubernetes**: `DeterministicRun` CRD + namespaced operator + Helm chart; Chaos Mesh CR compiles
  to a seed (or is refused with a reason); Pod Security caveat (`SYS_PTRACE`).
- **Formal core**: Lean 4 proof stack and 10 CBMC refinement harnesses over shared C decision cores.
- **Open source**, single C++23 binary `wb` built by FTLC; CI is disabled by the repo owner and
  every gate is a local command.

### 1.3 Mechanism side by side

| | Antithesis | world-balance |
|---|---|---|
| Level of determinism | deterministic **hypervisor** (VM-level; emulated CPU, virtual time, virtual network) | patched **Linux kernel** (x86_64 KVM, arm64 HVF) + userspace ptrace/seccomp + QEMU TCG (single vCPU) |
| What runs inside | your containers + deps + client + checkers in one VM | unmodified Linux binaries; whole real kernel untouched except time/RNG/sched/sleep |
| Speed | not published; simulated CPU, 10 GB VM, RDTSC/RDRAND "more expensive", idle fast-forward (unverified perf) | 0.62× native full kernel stack (`mitigations=off pti=off`), 0.39× light; 2.10× with default mitigations; ptrace 46.5–52.4×; seccomp 23.4–26.9× |
| Snapshot / branch | fast whole-VM snapshot/restore at any event, COW + page dedup, central to product | QEMU `savevm`/`loadvm` in replay (single vCPU, patched QEMU 8.2.2, QMP stop first); userspace `snapbranch` is deterministic replay to event N, not a memory image |
| Fault injection | network packets (latency, drop, partitions, clogs), node CPU throttling/pause/kill, thread pause (instrumented), clock skip, CPU modulation | syscall-boundary: disk errno, net loss/delay (no packet model), clock jump, proc kill/pause, sched pick; kernel lane covers the same six kinds for ≤32 events, actor 0 only |
| Exploration | RL-guided search over a multiverse tree; property-based assertions; triage/causality reports | `wb covloop` deterministic seed mutation with site-level COV feedback; 5 invariant checkers + custom oracle; no UI |
| Proofs | none published | Lean 4 (no `sorry`) + CBMC refinement of pure C cores (10 harnesses, 238 assertions) |
| Delivery | managed SaaS, billing per compute hour, retention 30d–1yr | open-source repo; kernel lane needs your own 6.12.99 build, patched QEMU, or arm64 Linux |

---

## 2. What world-balance proves formally, and what Antithesis implies by testing

### 2.1 What is actually machine-checked in world-balance v1.0

From `docs/spec.md` §4.1 and `docs/acceptance-v1.0.md` item 2 (re-run 2027-01-01 on `main` `5994121`,
`verify: ALL OK`, zero `sorry`, axioms only `propext`/`Quot.sound`/`Classical.choice`):

- **Effect model** (`formal/Detsim.lean`, `EffectHandle.lean`): same-seed determinism, suspend/resume
  equals an uninterrupted run, rollback restores state and truncates the effect table with no leak,
  forked branches are independent and commute, exactly-once per-index accounting; move-only C++
  `wb::EffectHandle` with compile-fail tests.
- **Seed**: grammar total and parsed fail-closed, canonical form, FNV-1a hash; C = Python = Lean
  agreement (199/199 hash differential, 120/120 parser, 600/600 glob vectors); CBMC refinement of the
  shared `seed_core.h` (8 assertions).
- **Clock / timers / RNG / schedulers**: clock contract arithmetic and step/granularity proofs, FIFO
  and seeded-bucket scheduler determinism and no-starvation, `sched.pick` fairness, RNG stream
  contracts per task/fork/arch, sleep-skip `VOp` advances; CBMC `vclock_core.h` (17) and
  `timerq_core.h` (21).
- **Fault selection**: half-open `until` windows, `count`, seeded `pct`, glob path matching, first/last
  active composition; CBMC `fault_core.h` (14), `kfault_core.h` (8), `ptrace_state.h` (14),
  `trace_decide.h` (29).
- **Oracle decision predicates**: five invariants sound and complete against their definitions; CBMC
  `inv.cpp` (7).
- **Multi-node lockstep**, **coverage-guided vs blind separation** (finite mutation-graph witness),
  **snapshot/branch model**, **eBPFOS component contracts**, **cross-arch parity** of visible
  clock/RNG/scheduler behaviour, **Chaos Mesh compiler** as a total function (141 real-CR vectors).

**Boundaries stated by the spec itself** (do not read the above as proving the shipped binary):

- Proofs hold for the **model** and the **pure shared C cores**; per the tracked gap list (N-1) the
  kernel/BPF bytecode bodies, the ptrace scheduling body and the remaining Lean↔C bridge are covered
  by differential tests and measurements only. N-4 (independent REALTIME/MONOTONIC, `timerfd`), N-5
  (formal link to QEMU snapshots), N-7 (live arm64 vDSO differential), N-8 (operational semantics of
  each fault event) remain open.
- The theorems are about **world-balance's own determinism and effect-accounting contracts**, not
  about the correctness of the program under test — world-balance's bug-finding comes from the oracle
  and from running the workload, same as any testing tool.

### 2.2 What Antithesis establishes by testing

- It establishes, **empirically**, that inside its deterministic VM the system under test is
  reproducible: the same run can be replayed to the same state; a found failure yields a replayable
  timeline and tooling to inspect it. This is an engineering guarantee backed by product behaviour,
  not a published theorem or audit (no formal proof or independent determinism audit is published).
- Its property-based search establishes that the stated properties held on the timelines that were
  actually explored (and fails them where a counterexample was reached). It implies **nothing** about
  paths the exploration did not cover; coverage of the state space is bounded by compute hours, the
  guidance heuristic and the properties written. The guidance component is described as RL-based;
  details are not public (unverified).
- The two therefore answer different questions: world-balance gives a machine-checked guarantee for a
  small, precise contract layer (why its rollback/branch/effect-index behaviour can be trusted), and
  measures determinism on concrete kernels; Antithesis gives breadth of exploration over one
  deterministic box and a managed workflow around it, without formal claims.

**In one sentence:** world-balance proves its own determinism invariants and measures determinism on
real kernels; Antithesis executes a wide, guided search in a deterministic VM and guarantees only
reproducibility of what it ran. Neither subsumes the other.

---

## 3. Measured evidence we have

All numbers below are the repo's committed measurements. Items re-run on 2027-01-01 in the v1.0
acceptance pass are marked **[re-verified]**; others are as recorded by their lanes.

### 3.1 Real Raft, 3 nodes, default config (`make raft-demo`) — `docs/raft-demo.md`

Unmodified `github.com/hashicorp/raft v1.7.2`, **default config** (no timeout overrides), three QEMU
TCG guests gated by one shared virtual clock; fault injected in guest at applied index 8, crashed
leader frozen with QMP; multiverse = all three guests `savevm cp1` at `FAULT_READY`, then `loadvm`
and branch A skips the fault, branch B injects it. Measured on the MacBook Pro (QEMU 11.1.2 TCG,
seed 7, N=20, 20 ms slices), `raft-demo: PASS wall=337.3s`:

| arm | runs | nodes | cmd_hash | log_hash | state_hash |
|---|---|---|---|---|---|
| no-fault baseline | 4/4 | 0,1,2 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| leader crash at k8 | 4/4 | 1,2 | `4e543caff6c6ff3f` | `9bc848d8f8aa111d` | `a8a2ea79068cdb4e` |
| multiverse branch A | 4/4 | 0,1,2 | `13bf853ff64d96b6` | `9e490feaa16bbdf2` | `a8a2ea79068cdb4e` |
| multiverse branch B | 4/4 | 1,2 | `4e543caff6c6ff3f` | `9bc848d8f8aa111d` | `a8a2ea79068cdb4e` |

That is: 4/4 repetitions produce one hash set per arm, and each replayed branch equals its baseline
exactly. Branch snapshots took ~11–16 s wall each. Directly killing the QEMU process was tried and
rejected because it broke shared-clock gating (clock skew ~0.9 s, duplicate/reordered commands).

### 3.2 Kernel lane (determinism + speed)

`kernel/a4`, `kernel/arm64`, `speed/RESULTS.md` (recorded by the lanes; not re-run in the v1.0
acceptance refresh):

- A4 workload seed 1: **100/100** `ccaf76fe843c8580` on x86_64 **and arm64** (same digest);
  seed 2: **20/20** `7324d7c671fed1c5`; TTL workload **100/100** `162380f3d28e8884`;
  multithread 14-thread workload **100/100** `e26f6da95af64123` with order hash
  `37788dc3beda20f5` equal on both architectures.
- Removing any one component (vDSO patch, eBPF clock, eBPF getrandom, kernel RNG, `fmod_ret` time,
  timer effect, `sched_ext`; 7 ablations on arm64, 4 on x86) makes the workload nondeterministic.
- Speed vs host native (x86 KVM, `mitigations=off pti=off`): full stack **0.62×**, light **0.39×**,
  default mitigations 2.10×; arm64 full **0.61×**, light 0.66×.
- QEMU snapshot: `H_record == H0 == H1 == H2` on patched QEMU 8.2.2; 4-node tree
  (`boot/fork/leaf-a/leaf-b`) verifies 4/4 from a clean build; leaf replay 0.34 s / 0.28 s.

### 3.3 Application pilots (11 real upstream binaries, 2027-01-01) — `docs/apps/README.md`

| app | status | hash / note |
|---|---|---|
| Kubernetes (kubeadm 3-node, Chaos Mesh → seed) | **MATCH** on both workers, same hashes across nodes (IOChaos EIO exit 3; TimeChaos `clock.jump`) | `e651df868b6fbd44`/`8c094843a505bc9c`; `c3e76dbed8698e10`/`c23f9d1e2a1b5224`; sonobuoy quick **not completed** |
| SQLite 3.55.0 (FTLC build) | **MATCH** 535 ev; EIO@93 **MATCH** | `0926d7c28bf570ee`; Tcl suite 0 failures over 1,957 tests / 11 files, 1/11 trace MATCH |
| TiDB v8.5.8 (native PD+TiKV+TiDB) | **MATCH** (seed 7 same, seed 8 differs) | `f374306a7193429b`; **lockstep lane FAIL** (4 QEMU guests, max skew 28.41 ms, no SQL result) |
| Envoy 1.40.2 | kernel lane **MATCH** on two boots; ptrace lane **DIVERGED** | client `63987023bed3b19b`, 242 stats `7d356afa62fc5ed7`; ptrace first diff event 451; suite not run |
| nginx | **MATCH** serving 335 ev (`-t` 302 ev; both reps exit 0) | `eb95324e87eb5cbd`; suite under wb pending |
| Redis 7.0.15 | **MATCH** serving 756 ev, RDB/AOF MATCH | `e2d2f90854dd21a4`; Tcl suite sample 1252 ok / 0 err (not finished) |
| PostgreSQL 17.12 | **MATCH** 1474 ev incl. WAL EIO + SIGKILL recovery | `d279fc8b1b44b355`; `pg_regress` 208/229 (21 fail: FTLC cannot build `.so`) |
| memcached 1.6.38 | **DIVERGED** (shutdown path) | 236/242 identical before; no MATCH yet |
| Kafka KRaft broker | **DIVERGED** (`/proc/stat` leak / threads); JVM `-version --sched` MATCH 4274 ev | JVM `f80a7e0785575d46`; suite not run |
| DuckDB v1.1.3/2.0.1 | **MATCH** with `--sched` (query/file/EIO/clock/2.0.1); `SELECT random()` **DIVERGED** (libstdc++ RDRAND) | query `01197b1c1deaa498`; ported SQL sample 10/22 MATCH |
| CPython 3.13 | **MATCH** 6/7 parts (1592 ev combined); `multiprocessing` FAILS; suite DIVERGED | combined `37689a6be644732f` |
| Node.js v22.23.5 | **DIVERGED** (futex/thread interleave, `/proc/self/maps`) | native 12/12 pass; under wb all tests exit 0 but diverge |

### 3.4 Gates

- v1.0 acceptance: **10 PASS / 0 FAIL / 0 PARTIAL** (`docs/acceptance-v1.0.md`); refresh on `main`
  5994121 **[re-verified]**: proof gate `verify: ALL OK` (CBMC 10/10, 238 assertions), sanity
  25/25, `demo.sh` OK in 2 s.
- Observation-leak gate: **10/10 probes PASS** (`docs/leak-gate.md`), RDRAND/RDSEED remains OPEN.
- Userspace demo (fresh clone, egress-a): same-seed `RESULT: MATCH` trace `e73affc53e715014`,
  fault seed `4e07f78c37fbabb8`, oracle PASS/forbid PASS, covloop `covbh` 34 ids / 14 behaviours vs
  `blind` 37 ids / 5 behaviours.
- eBPFOS component layer: two independent boots byte-identical (sha256 `c8dadcaf…`); 4 verification
  arms pass; `apache-fastpath` 17.36–17.67× native after `no5lvl`/patch.

---

## 4. Where we are clearly behind

1. **Managed product and UX.** Antithesis is a hosted platform: config image, run view, triage
   reports, findings history, causality analysis, retention, run summaries, per-container CPU/memory
   accounting, fast idle fast-forward. world-balance is a repo and a CLI: no UI, no reports, no
   history, no time-travel debugger. The VM snapshot tree exists (`wb tree`) but has no UI, and the
   userspace branch is replay, not a memory snapshot.
2. **Installation and onboarding.** Antithesis runs stock Docker containers against
   `docker-compose.yaml`. world-balance's strongest lane needs you to build Linux 6.12.99 with its
   patches, a patched QEMU 8.2.2, or an arm64 kernel; "kernel pieces are build-and-boot recipes, not
   one-command installs". The userspace lane is Linux x86_64 only, and multithreaded targets need
   `--sched` whose deterministic scheduler is incomplete (no epoll/poll/timerfd readiness model;
   Envoy under `--sched` is ~100 s per request and still diverges).
3. **Distributed reach.** Antithesis simulates a whole multi-container system with packet-level
   network faults: baseline latency/drop, partitions, clogs, node CPU throttling, node pause/kill,
   clock skips. world-balance has lockstep multi-node (`wb multi`, N=2/4/8 in simulation; real 3-node
   Raft) and the QEMU-guest coordinator, but the TiDB lockstep run produced no SQL result, network
   faults stop at the syscall boundary (no packet-level TCP model, no bandwidth/routing/partitions),
   and no run approaches Antithesis's container fleet at scale or duration.
4. **Customer evidence.** None. v1.0.0 was released 2027-01-01 with internal measurements only.
   Antithesis has a published commercial tier and public customer-facing material; we have posted
   numbers, not independent users or externally audited results.
5. **Breadth of app coverage.** Of the 11 real-app pilots, 5 are DIVERGED or partially DIVERGED on
   the default path (memcached, Kafka, DuckDB `random()`, Node.js; CPython multiprocessing), and for
   almost no app was the upstream test suite run to completion under `wb` (SQLite and PostgreSQL were
   the exceptions and both had gaps: `.so` linking for PostgreSQL). Antithesis's pitch is running
   the user's existing test harness / property suite.
6. **Exploration sophistication and throughput.** Antithesis runs an RL-guided multiverse search
   with fast whole-VM branching. world-balance's `covloop` is site-level COV feedback on a synthetic
   workload, proofs cover a finite separation witness, and the VM lane is single-vCPU record/replay
   with manual `savevm`/`loadvm`, ~0.3–0.35 s per branch replay on a 4-node tree, measured on one
   Mac.
7. **Fault catalog.** Antithesis's fault types include node throttling, CPU modulation, graph-level
   partitions and network clogs as first-class controls. Ours: six fault kinds, 32-event cap in the
   kernel lane, `path` glob refused there, `proc.kill`/`proc.pause` only actor 0, no negative clock
   jumps, `net.loss` on `sendmsg` falls through.

---

## 5. Where we differ in kind

- **Kernel-level determinism vs VM-level determinism.** Antithesis intercepts below the guest OS: an
  emulated CPU and virtual time inside its own hypervisor, so it controls `RDTSC`/`RDRAND`, interrupt
  delivery, virtual devices — maximum control, at the price of an emulated machine. world-balance
  keeps the real Linux kernel and hardware virtualisation (KVM/HVF), and patches only the
  nondeterministic sources (vDSO clock redirection, seeded RNG, `sched_ext` dispatch, sleep-skip),
  so the workload runs at 0.62× native on real Linux and the same seeded contract holds on x86_64
  and arm64. Control vs fidelity/speed is the fundamental trade-off: Antithesis can control things
  we leave to hardware (and can time-travel anywhere); we can run near-native across two
  architectures and keep a syscall-level trace/hash that a VM-level black box does not produce.
- **Machine-checked proofs vs property testing.** Lean 4 + CBMC proofs of the deterministic-effect
  contract, seed grammar/hash, oracle predicates, scheduler/clock/RNG models, fault selection and
  the Chaos Mesh compiler, with a public list of exactly what is still unproved. Antithesis publishes
  no formal guarantees: its determinism is asserted from engineering, its bug-finding is empirical.
- **Fault anchoring.** Antithesis faults are attached to its simulated devices and scheduler (network
  packets, node CPU share, threads). world-balance faults are attached to the deterministic syscall
  sequence index (`at=`, `until=`) — reproducible bit-for-bit, compiled from Chaos Mesh CRs, and
  refused rather than approximated when a CR cannot be expressed exactly.
- **Open source vs closed SaaS.** world-balance is one open repo (FTLC-built, local gates, CI
  disabled by owner); Antithesis is a closed platform with per-core-hour pricing and a managed
  environment. That means our claims can be re-run by anyone with the hardware we name; theirs cannot
  be reproduced outside their service.
- **Snapshot granularity.** Antithesis snapshots the whole system (all containers, one VM) at an
  event and branches in parallel. world-balance has a VM-level snapshot per single-vCPU guest
  (`savevm`/`loadvm`) plus the lockstep coordinator, and a userspace "snapshot" that is replay to
  an event index (`snapbranch`, `E3`-accounted) — not a memory image.
- **What is out of scope for each.** Antithesis requires containers + its VM and does not offer
  alternative CPU architectures or nested hardware virtualization (public docs). world-balance's
  userspace tracer is x86_64-only; its VM snapshot refuses `smp>1`; its proofs stop at the model and
  the shared C cores; its oracle covers single-threaded state invariants and cannot detect data
  races.

---

## Honest status of the claims in this document

| claim | status |
|---|---|
| world-balance Lean proofs (no `sorry`, listed theorems, CBMC 10/10 238 assertions) | re-run 2027-01-01 (`verify: ALL OK`) |
| userspace demo / sanity 25/25 / leak-gate 10/10 | re-run 2027-01-01 (demo, sanity); leak-gate as recorded 2027-01-01 |
| kernel lane hashes, arm64, QEMU snapshot, Raft 4/4 | recorded by their lanes; **not re-run** in the v1.0 acceptance refresh |
| app pilot numbers | as recorded in `docs/apps/*.md` (single-workload runs, 2027-01-01) |
| Antithesis mechanism, pricing, fault types, environment limits | read from antithesis.com 2027-01-01 |
| Antithesis "tens/hundreds of thousands of universes", RL guidance details, snapshot COW/dedup internals, performance | vendor public statements; **(unverified)** by us |

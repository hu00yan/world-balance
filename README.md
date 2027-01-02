# world-balance

> alias: **haschwalth** — **v1.0.0** (2027-01-01)

Determinism testing for Linux binaries, from a plain userspace tool up to kernel-level
deterministic time and RNG. Same seed → same trace; inject faults at any syscall sequence
point; check invariants; explore the fault-plan space with coverage feedback.

Everything here is the productized result of the `detsim` swarm (lanes A, A3, B/B2, F, F3,
FORM, G/G2, H2, harness, eBPF) — every piece below carries the measurement that proved it
and the command that reproduces it.

## Determinism routes (fastest first)

| route | what runs the guest | 500k bench vs native | status |
|---|---|---:|---|
| **microVM — Cloud Hypervisor (primary)** | Cloud Hypervisor v55.0 on KVM + patched 6.12.99 kernel (`docs/microvm-route.md`) | **0.40×** | A4 100/100, seed2 50/50, TTL 50/50, MT 4-vCPU 30/30, virtio-blk/net pins, snapshot/restore/fork == straight run; **2/8-node CH lockstep == sim/QEMU pins** + time travel PASS; virtual `/proc/uptime` behind `CONFIG_DETSIM_VCLK`; boot 0.53 s, snapshot 0.1 s |
| QEMU + KVM | QEMU on KVM + same kernel | 0.41× | same A4/TTL pins; QEMU savevm/record-replay available |
| QEMU TCG (± icount) | QEMU TCG (no KVM) | 7.8× (13.4 s) | **fallback only on hosts without KVM**; icount pins verified |
| arm64 HVF (Apple Silicon) | QEMU `-M virt -accel hvf` + arm64 6.12.99 | 0.61× | A4/TTL/MT pins equal to x86 (`kernel/arm64/`) |
| userspace tracer | ptrace / seccomp user-notif (no kernel) | 46–52× / 23–27× | same-seed MATCH, no privileges needed |

**CI is disabled repo-wide by the owner.** The workflow files under `.github/workflows/` are
kept as templates only; no CI status is used as evidence. Every gate below is a local command
whose quoted output comes from a real run (`docs/acceptance-v1.0.md` lists the v1.0 ones).

## What v1.0 means

v1.0 is the first release where the determinism claims have a machine-checked core and a
tracked list of what is still open. The contract is [`docs/spec.md`](docs/spec.md):
behaviour IDs (`DET-1` … `ORC-4`), the requirement → proof matrix (§4.1), and the
unproved-obligation register (§4.3, `N-1` … `N-15`). The acceptance run is
[`docs/acceptance-v1.0.md`](docs/acceptance-v1.0.md): **10 PASS, 0 FAIL, 0 PARTIAL** on
`main` (`49db95e` plus the follow-ups recorded there).

**Proved (Lean 4 + CBMC, re-run locally by `make formal` and `formal/cbmc/run.sh`)**

- The abstract effect model: same-seed determinism, suspend/resume, rollback that truncates
  the effect table, branch independence, exactly-once effect accounting — and two bug
  witnesses so the theorems are not vacuous (`formal/Detsim.lean`).
- The `wb::EffectHandle` linear API against EFF-1..6 (`formal/EffectHandle.lean`, plus
  compile-fail tests in `tests/linear_effect_neg_*.cpp`).
- detsim-seed parser, canonicaliser and FNV-1a hash: C = C++ = Lean over the corpus
  (`diff_seed_hash.cpp` 199/199), grammar acceptance (`formal/SeedGrammar.lean`), and the
  shared C core (`SeedCore`, CBMC `seed_core.h` 8/8).
- The five oracle invariants and their decision predicates (`check* = true ↔ invariant`),
  custom and lightweight oracle paths, and the callback/observation model (`Oracle*.lean`,
  `OracleCallbacks.lean`, `OracleProducer.lean`; CBMC `inv.cpp` 7/7); the observation
  differential for shipped workload callbacks is still N-11.
- Clock, RNG and scheduler contracts: `CLK-1` clock arithmetic and TTL/timer ordering,
  `RNG-1` per-task/fork/arch fill, `SCH-1`/`SCH-2` FIFO and seeded-bucket scheduling,
  `SCH-3` userspace `sched.pick` fairness (`Clock.lean`, `TimerQ.lean`, `Rand.lean`,
  `RngTask.lean`, `VdsoRng.lean`, `Sched.lean`, `SchedBucket.lean`, `SchedPick.lean`).
- Fault selection: half-open `until` windows, `count`, seeded `pct` rolls, `glob` path
  matching, first/last-active composition (`Fault.lean`, `GlobVectors.lean` 600 vectors;
  CBMC `fault_core.h` 14/14, `kfault_core.h` 8/8, `ptrace_state.h` 14/14,
  `trace_decide.h` 29/29).
- Multi-node lockstep (`Lockstep.lean`, `NodeModel.lean`), coverage-guided separation from
  blind (`Cov.lean`), snapshot/branch/IO models (`Snapshot.lean`), eBPFOS component
  contracts (`Ebpfos.lean`), cross-arch parity wrappers (`ArchParity.lean`), the Chaos Mesh
  compiler as a total function (`ChaosMesh.lean` + 141 real-CR vectors), and the A4 eBPF
  effect core (`EffCore.lean`).
- CBMC code-level refinement: **10 harnesses / 238 assertions**
  (`seed_grammar` 98, `kfault_core` 8, `inv` 7, `seed_core` 8, `vclock_core` 17,
  `timerq_core` 21, `eff_core` 22, `fault_core` 14, `trace_decide` 29, `ptrace_state` 14),
  all `VERIFICATION SUCCESSFUL`.

**Measured only (repeated runs / ablations, not a theorem)**

- The concrete kernel, eBPF and QEMU implementations: A4 100/100 `ccaf76fe843c8580`
  (x86 and arm64), TTL 100/100 `162380f3d28e8884`, MT 100/100 `e26f6da95af64123`
  (order hash `37788dc3beda20f5` on both arches), all ablations nondeterministic.
- The kernel fault engine on x86_64 and arm64 (FLT-1..6), whose decisions come from the
  proved `shared/fault_core.h` core but whose BPF bodies are not refined; the arm64 and
  x86 fault-arm hashes are identical.
- QEMU snapshot/time travel (`H_record == H0 == H1 == H2`), the 4-node snapshot tree, the
  real 3-node HashiCorp Raft determinism/crash/multiverse demo, and the Kubernetes CRD +
  operator end to end.
- Speed: 0.62× host native x86 (light 0.39×), 0.61× arm64 (light 0.66×), eBPFOS
  17.36–17.67×; and the userspace quickstart/oracle/covloop numbers.

**Not claimed** — anything whose row in §4.1 points at an open `N`: the remaining
tracer/BPF bytecode refinement (N-1), independent REALTIME/MONOTONIC and `timerfd` (N-4),
the formal link to QEMU snapshots (N-5), the arm64 vDSO live differential and RNG-fill CBMC
refinement (N-7), the operational semantics of each fault event (N-8), and the
observation differential for shipped oracle callbacks (N-11). Closed gaps are marked closed
in §4.3. General-purpose claims (SMP determinism, arbitrary host state, real networks,
packet-level faulting) stay out of scope — see "What this cannot do" below.

## 60-second quickstart

Prerequisites: Linux x86_64 (the userspace tracer), `make`, FTLC (`ftlc` on PATH or
`~/ftlc`). Nothing else: the whole stack is C++23 built by FTLC — the lockstep cluster,
Raft guests and coordinators, the Lean differential drivers, the QEMU tools, the K8s
operator and the workload scripts were ported off Go and Python and those runtimes are no
longer required or present. arm64 (Apple Silicon) is the kernel-level route — see "arm64" below,
`docs/arm64-parity.md` and `docs/arm64-port.md`.

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh
```

`./demo.sh` builds with FTLC and runs the whole loop — build + `wb doctor`, same seed twice,
inject a fault, oracle hit, coverage loop. Verbatim output on a clean checkout
(egress-a, Linux 6.18 x86_64, FTLC 0.4.22, 2027-01-01; **1 s wall**):

```text
== [0/4] build with FTLC + doctor
$ make -j8
built wb + harness + oracle + covloop workloads (0s)
$ ./wb doctor
[OK  ] runtime                          C++23 / FTLC single binary
[OK  ] platform                         Linux/x86_64
[OK  ] ftlc                             /home/boxd/ftlc — ftlc 0.4.22 (x64-linux)
[OK  ] harness binaries                 harness/bin/{tracesample,tracediff,target,...}
[OK  ] oracle workload                  oracle/bin/kvd2i_m0
[OK  ] covloop workload                 covloop/bin/kvd3
[OK  ] ptrace trace self-test           MATCH events=27 hash=ad34a77a6e6aff10 exit_A=0 exit_B=0
[OK  ] qemu (optional, VM snapshot)     /usr/bin/qemu-system-x86_64 — QEMU emulator version 8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.20); time travel needs the patched 8.2.2 build (qemu/snapshot-time-travel.md)
[OK  ] kernel caps (advanced, optional) btf=no tracefs=no sched_ext=no kcov=no  — vDSO/RNG patches, sched_ext and eBPF need the kernel work in kernel/

doctor: READY — run `wb run --seed 7 -- ./your-binary args`

== [1/4] same seed twice -> identical trace
$ ./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /home/boxd/wb-v1-clean/.wb/runs/run-20270101-030708
rep1   exit=0   events=39   hash=3d1b9ab5b7a43ee9 events=39 exit=0
rep2   exit=0   events=39   hash=3d1b9ab5b7a43ee9 events=39 exit=0
diff  rep1 vs rep2: MATCH events=39 hash=3d1b9ab5b7a43ee9 exit_A=0 exit_B=0
RESULT: MATCH

== [2/4] inject a fault: EIO on disk ops at syscall seq 10
$ ./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
.wb/fault.seed hash=4e07f78c37fbabb8
$ ./wb seed show .wb/fault.seed
seed=1
disk.errno at=10 count=1 errno=5 ops=15

== [3/4] oracle: kvd2i_m0 (buggy) must fire atomicity; logq (clean) must stay quiet
$ ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile .wb/fault.seed --expect atomicity
bin    oracle/bin/kvd2i_m0
seed   1  plan=4e07f78c37fbabb8
exit   0
INVSTAT checks atomicity=1 durability=1 recovery_consistency=1 monotonicity=15 idempotence=1 fires atomicity=1 durability=1 recovery_consistency=0 monotonicity=0 idempotence=0
fires atomicity=1 durability=1
RESULT: PASS — expected invariant(s) fired: atomicity
$ ./wb oracle --bin oracle/bin/logq --ops oracle/seeds/lq.seed --seed 1 --forbid atomicity,durability,recovery_consistency,monotonicity,idempotence
bin    oracle/bin/logq
seed   1  plan=0afea67c08db1dd4
exit   0
INVSTAT checks atomicity=0 durability=2 recovery_consistency=3 monotonicity=11 idempotence=3 fires atomicity=0 durability=0 recovery_consistency=0 monotonicity=0 idempotence=0
fires  none
RESULT: PASS — no forbidden invariant fired

== [4/4] coverage-guided seed loop, 100 iters x 2 arms
$ ./wb covloop --iters 100 --reps 1 --arms covbh,blind --out .wb/results_seed.json
[seed] init hash=5095a5745dece7e9: 24 cov ids, bh=10c40fc5bb694f2f, violations=0; deterministic rerun OK
[seed] rep=0 arm=covbh  cov= 34 corpus= 14 behaviors=  14 viol=yes@21
[seed] rep=0 arm=blind  cov= 37 corpus=  1 behaviors=   5 viol=yes@12
wrote .wb/results_seed.json

demo: OK in 1s
```

Re-record that transcript any time with `docs/record-quickstart.sh` (plain text, no
asciinema); the checked-in copy is [`docs/quickstart-transcript.txt`](docs/quickstart-transcript.txt).
The same commands by hand, plus the per-step reading of each result:
[`skills/world-balance/SKILL.md`](skills/world-balance/SKILL.md).

To put it in **your own repo** (vendors the tool, builds it with FTLC, and optionally installs
the agent skill + CI workflow):

```sh
./wb install --into /path/to/your/repo --with-skill --with-ci
# then in that repo:
./tools/world-balance/wb doctor --build
./tools/world-balance/wb run --seed 7 -- ./path/to/your-binary args
```

The agent-facing instructions are in [`skills/world-balance/SKILL.md`](skills/world-balance/SKILL.md);
the GitHub Actions template is [`ci/world-balance.yml`](ci/world-balance.yml).
The `wb` CLI, seed parser, mutation, coverage loop and scan are C++23 compiled by FTLC into a
single binary; the ptrace tracer (`harness/`) and the kernel/bpf ABI layers stay C headers.

## What is here

| path | what it is | status / evidence |
|---|---|---|
| `seed/` | **detsim-seed v1.1** text event-list format: canonical form, FNV-1a hash, strict fail-closed parser, `proc.kill`/`proc.pause`/`pct`/`path`/`until`, `from-chaosmesh`; C++ reference twin + C/C++ parsers generated from one grammar table | C = C++ = Lean hash equality (199/199), parser differential 120/120, grammar table CBMC 98 assertions, harness sanity **25/25** (`seed/SPEC.md`, `seed/REPORT.md`) |
| `harness/` | ptrace tracer `tracesample`, `tracediff`, `snapbranch`, `fasttrace` (seccomp user-notif), `speedbench`, in-process `detsim_trace.h`; decision logic delegated to `shared/ptrace_state.h` + `shared/fault_core.h` | same-seed MATCH, different-seed first divergence, 4/4 snapbranch, **25/25** `harness/tests/sanity.sh` (including v1.1 `proc.kill` exit 137, `pct`, `path`, `until`, `proc.pause`, strict parser, C=C++=wb hash `241e3193ba64bec4`); ~68× slower than native (ptrace), fasttrace 2.2× faster than ptrace (`harness/README.md`) |
| `oracle/` | reusable 5-invariant oracle library `inv.hpp`/`inv.cpp` (atomicity, durability, recovery_consistency, monotonicity, idempotence) + `kvd2i` mutant matrix + clean `logq` workload + `wb scan` | each mutant caught by its own invariant, clean workload 0 fires over 100 random plans (`oracle/README.md`) |
| `covloop/` | coverage-guided seed exploration (`wb covloop`, C++23; seed = fault plan) + `kvd3` workload with COV sites + behavior hash + oracle | covbh 38 ids vs blind 33, ~6.5× distinct behaviors, oracle hit in every rep (`covloop/README.md`) |
| `kernel/laneA/` | kernel-side determinism: vDSO/timekeeping patch script + FTLC eBPF raw-tracepoint loader (`bpfdet.c`) + **E2 FTLC-only struct_ops sched_ext loader** (`scxraw.c`) | vDSO pinned to virtual clock on patched 6.12.99, two boots IDENTICAL; E2 raw `bpf()` struct_ops FIFO works (`kernel/laneA/DESIGN.md`) |
| `kernel/a3/` | kernel-side deterministic RNG (per-task SplitMix64 stream, global/optin scope, `/proc/<pid>/detsim_rng`) | 3 boots identical, seed change changes stream, optin scope isolates, and it is **faster** than CRNG (−24% syscall, −90% kernel `get_random_bytes`) |
| `kernel/ebpf/` | eBPF capability probes (what stock kernels allow: raw tracepoint vs fmod_ret vs struct_ops), hand-written BPF bytecode | capability table for boxd 6.18 / Ubuntu 6.8 / 6.17 (`kernel/ebpf/README.md`) |
| `kernel/a4/` | whole-guest integration: vDSO patch + seeded RNG + raw-tp clock + syscall-boundary `time()` hook + sleep-skip fmod_ret + sched_ext FIFO in one boot (`detsim_eff.c`, FTLC), plus the **v1.0 fault-event engine** (FLT-1..6: `clock.jump`, `disk.errno`, `net.delay`, `net.loss`, `proc.kill`, `proc.pause`) driven through `shared/fault_core.h` | 100/100 identical hash with the full stack, each of the six ablations nondeterministic; fault arms match on repeated boots (`kernel/a4/results/out3_faults.txt`, `kernel/a4/README.md`) |
| `speed/` | SPEED lane: KVM + patched guest kernel vs ptrace/seccomp, and the **layer boundary table** (`LAYERS.md`: what we take over / forward to the real kernel / leave to hardware) | full A4 stack with `mitigations=off pti=off`: **0.62× host native** (light stack 0.39×) vs ptrace 46.5–52.4×, seccomp 23.4–26.9× (`speed/RESULTS.md`, `speed/README.md`) |
| `kernel/ebpfos/`, `docs/ebpfos-5level.md` | eBPFOS 7.1.8 finding: the `copy_table+0x8f` crash is a 5-level paging (LA57) bug in `ptview.c` `map_page()`, which walks only 4 levels; workaround boot parameter **`no5lvl`** (or `-cpu host,la57=off`), real fix `kernel/ebpfos/ptview-5level.patch` (adds the P4D level + entry checks) | validated on egress-b; unblocks the per-netns HTTP fastpath: **apache-fastpath 17.67× native (p99 6.61 → 0.141 ms)** with `no5lvl`, **17.36× (p99 5.75 → 0.116 ms)** on the patched 5-level kernel; redis-get publish/rollback ok (`docs/ebpfos-5level.md`) |
| `kernel/a2/` | round-1 sched_ext study (`detsched.bpf.c`, `scxload2.c`) | kept for provenance; E2 in `kernel/laneA` is the working loader |
| `kernel/arm64/` | **arm64 kernel route**: self-built arm64 Linux 6.12.99 + QEMU `-M virt -accel hvf` on Apple Silicon; vDSO patch, arm64 raw-tp clock (`clock_gettime` 113 + `gettimeofday` 169), `times` fmod_ret, kernel RNG, sleep-skip with virtual advance, sched_ext (single-DSQ FIFO + SMP seeded buckets `detsched2.bpf.c`), the **fault-event engine**, all in one boot (`detsim_eff_arm64.c`, `workload_mt.c`, FTLC a64-linux) | A4 seed 1 **100/100** `ccaf76fe843c8580` (same digest as x86), seed 2 20/20 `7324d7c671fed1c5`, TTL 100/100 `162380f3d28e8884`, 7 ablations nondeterministic; 14-thread SMP mode 2 **100/100** `e26f6da95af64123` with order hash `37788dc3beda20f5` equal to x86; fault-arm hashes identical to x86; all-surface probe 11/11 `6953b630f28f126b`; speed **0.61× full / 0.66× light** vs host native (HVF); parity table `docs/arm64-parity.md`, port table `docs/arm64-port.md`, recipe `kernel/arm64/README.md` |
| `qemu/tree/` | snapshot-tree manager (`detsim-tree`): build a 4-node tree (boot → fork → leaf-a/leaf-b), list/show/path/replay/verify; reachable as `wb tree`. Needs the patched QEMU + treeguest initramfs | TREE handoff: 4/4 verify, `tree.json` sha256 stable across 3 builds, leaf replays MATCH (0.34/0.28 s) |
| `qemu/b/`, `qemu/b2/`, `qemu/b3/` | QEMU TCG deterministic-config work: `-icount shift=0,sleep=off,align=off`, `thread=single`, fixed RTC, no rdrand/rdseed; **snapshot/time travel patch** (`b/qemu-8.2.2-detsim-b.patch`); **device determinism** (timers/block/net/serial/kbd) | 5/5 byte-identical guest time; icount costs ~1.0–1.1× of plain TCG on normal loops; patched 8.2.2 record/replay: `savevm` mid-run then `loadvm` twice, `H_record == H0 == H1 == H2` single-vCPU; timers 2/2 with icount, block needs `blkreplay`, net needs `filter-replay`, `sleep=off`+`rr=record` drops external input (`qemu/b2/README.md`, `qemu/snapshot-time-travel.md`, `qemu/devices.md`) |
| `cluster/` | **multi-node deterministic lockstep**: single-process N-node cluster simulator (FoundationDB-style shared logical clock + seeded link model) and a socket/QMP lockstep coordinator driving real QEMU TCG guests; deterministic fault injection (`--fault-node/--fault-pct/--fault-from-ms/--fault-to-ms`); C++ only, FTLC-built; wired as `wb multi` (sim/socket/verify) | N=2, 4, 8 guest traces byte-identical across runs and equal to the in-process simulator; N=2 100 ms (451 steps / 323 sent / 266 delivered / 57 dropped, hashes `b2b18f948506aecf` / `c8bfd227930b75cd`) and N=8 1 s; `wb multi --verify` asserts sim = socket (`cluster/README.md`) |
| `cluster/raft/` | **real Raft**: unmodified `github.com/hashicorp/raft v1.7.2`, default config, in QEMU TCG guests gated by one shared virtual clock; 3-node run with deterministic leader crash at applied index 8 and QMP `savevm`/`loadvm` multiverse branch replay | `make raft-demo`: 4/4 no-fault, 4/4 crash, 4/4 multiverse (branch A == no-fault, branch B == crash); hashes in ["Raft demo"](#raft-demo-3-node-real-hashicorp-raft) and `docs/raft-demo.md` |
| `formal/` | Lean 4 proof stack: effect-table semantics and `EffectHandle`, seed parser/grammar/hash, five oracle invariants + custom/lightweight paths, clock/timer/RNG/scheduler contracts, fault windows/count/pct/glob composition, multi-node lockstep, coverage separation, snapshot/IO, eBPFOS component contracts, cross-arch parity, Chaos Mesh compiler totality; `formal/cbmc/` refines the shared C cores (10 harnesses) | `make formal` green: zero `sorry`, only `propext`/`Quot.sound`/`Classical.choice`, `diff_seed_hash` 199/199, `seed_parse_diff` 120/120, `ptrace_state_diff` 800/800 + 500/500 globs, `compose_diff` 60/60, `verify: ALL OK`; CBMC **10/10** harnesses `VERIFICATION SUCCESSFUL` (`formal/README.md`, proof matrix below) |
| `ci/world-balance.yml` | GitHub Actions template: build with FTLC, deterministic regression + oracle + short covloop | userspace only — see CI section |
| `src/wb/` → `wb` | the CLI + seed parser + mutation + coverage loop + scan, **C++23 built by FTLC, one binary**; only kernel-ABI pieces (ptrace tracer, raw BPF/struct_ops, BPF bytecode) stay C headers in `harness/` and `kernel/` | `wb doctor | build | seed | run | diff | oracle | scan | covloop | install | multi | tree`; `wb seed from-chaosmesh`, sparse `wb install` (119 files) |
| `shared/` | small C cores shared by tracer, kernel and eBPF: `fault_core.h`, `kfault_core.h`, `kfault_bpf_core.h`, `ptrace_state.h`, `vclock_core.h`, `timerq_core.h`, `eff_core.h`, `trace_decide.h`, `seed_grammar.h` | each pure core has a CBMC refinement harness and a Lean model (see proof matrix) |
| `docs/spec.md`, `docs/acceptance-v1.0.md` | the v1.0 contract (behaviour IDs, proof matrix §4.1, gap list §4.3) and the §5 acceptance run | **10 PASS, 0 FAIL, 0 PARTIAL** |
| `deploy/k8s/`, `deploy/operator/` | **Kubernetes**: `DeterministicRun` CRD + namespaced C++ operator (`wb.dev/v1alpha1`, FTLC-built), `Dockerfile` (wb-runner, FTLC), pod entrypoint, Helm chart `wb-runner` (ConfigMap + Job); `wb seed from-chaosmesh` compiles TimeChaos / NetworkChaos loss+delay / IOChaos fault / PodChaos pod-kill into a seed or refuses with a reason | End-to-end on egress-a's k3s with the real image: operator-created Job pod `Succeeded`, `.status` `match: true, planHash: e651df868b6fbd44, traceHash: 487f211334a69847`; entrypoint twice on egress-a gives the same `trace-hash=bdafe37e5204a66b`; unsupported IOChaos latency → `RESULT: REFUSED` exit 2; `helm lint` clean, namespaced RBAC only (`docs/k8s-e2e-egress-a.md`, `deploy/k8s/README.md`, `deploy/operator/README.md`) |
| `skills/world-balance/SKILL.md` | instructions for an agent to install and use it on its own repo | tested from a clean clone end to end |
| `docs/pilot-pcache-proto.md` | real pilot on `hu00yan/pcache-proto` (multithreaded FTLC C++ engine): 9 gaps found, first 4 fixed and re-measured (PID/TID virtualisation, virtual sleep advance, custom/lightweight oracle, covloop/CI guards) | selftest `fail: ttl expiry` → exit 0 and **MATCH** 6476 events with `--sched`; visguard 53 diffs → **MATCH**; `wb oracle --expect-exit/--expect-output` PASS; covloop refuses `cov=0` (`docs/pilot-pcache-proto.md`) |
| `docs/apps/memcached.md`, `docs/apps/postgresql.md` | real third-party apps on the ptrace lane: memcached 1.6.38 (set/get workload + `proc.kill`/`disk.errno` seeds) and PostgreSQL 17.12 (single-user WAL workload + disk-EIO PANIC + SIGKILL crash/recovery) | memcached 236/242 events identical (6 diffs = `clone3` returns not normalised; `--sched` deadlocks on `epoll_wait`); PostgreSQL 1460/1474 identical (14 diffs: PIDs not virtualised, `/proc/meminfo`, `sockaddr_un` padding, kernel-assigned shm id); fault runs `RESULT: MATCH` |
| `docs/apps/nginx.md`, `docs/apps/redis.md` | serving workloads under `--sched`: nginx 1.24.0 four HTTP GETs; Redis 7.0.15 SET/INCR/LPUSH/SAVE/AOF/SHUTDOWN | nginx **MATCH** 335 events `2ed4e24069c48cb9` (virtual PID/clock, zero teardown hang); Redis **MATCH** 756 events `56b94292656ae1cd` (replies=9, exit=0); generic `fork`+`waitpid` and `unshare -rpf` MATCH after `99c1250` |

## The seed format (why it is the backbone)

One text file drives the ptrace tracer, the in-process API and the coverage loop:

```
# detsim-seed v1 seed=1
clock.jump at=1 ms=5000
disk.errno at=10 errno=EIO ops=write,fsync count=1
net.loss at=1 pct=25
sched.pick at=3 actor=2
effect.rand at=4 value=deadbeef
```

The parser is `src/wb/seed.cpp` (C++23); `seed/seed_twin.cpp` is kept only as a reference twin
whose hashes are checked equal. `hash` = FNV-1a 64 over the canonical text; the trace header carries the plan hash
(`# detsim-trace v1 seed=<n> plan=<16-hex> lane=<ptrace|inproc|seccomp_notif>`), so a trace
names the exact seed that produced it. Full grammar, canonicalisation rules and CLI are in
[`seed/SPEC.md`](seed/SPEC.md).

## Proof matrix (v1.0)

Condensed view of [`docs/spec.md`](docs/spec.md) §4.1; exact theorem names and evidence are
there. **L** Lean, **T** type/contract structure (not a full linear type system, see N-2),
**W** runtime witness, **D** differential test, **E** measurement/ablation, **N** open gap
in §4.3.

| area | requirement IDs | means | status |
|---|---|---|---|
| effect model: determinism, suspend/resume, rollback, fork, linear accounting | `DET-1`, `DET-3`, `EFF-1..6` | L + T + W | model and move-only `EffectHandle` API proved; remaining handler/bridge refinement N-1 |
| seed format, grammar, canonical hash | `DET-5`, `FLT-9` | L + D + CBMC | grammar and canonical/hash cores refined (CBMC 98 + 8); 199/199 hash, 120/120 parser differential |
| cross-arch parity | `DET-4` | L + D + E | model proved (`ArchParity.lean`); same digests/order hash on both arches; trace parity `69e27bee710b00d1` |
| clock, timers, sleep-skip | `CLK-1..3`, `TMR-1..2` | L + E + CBMC | contracts and timer queue proved (CBMC 17 + 21); independent RT/MONO and `timerfd` N-4 |
| RNG | `RNG-1` | L + E | per-task/fork/arch + vDSO/4096-cap model witnesses; live arm64 differential and RNG-fill CBMC N-7 |
| schedulers | `SCH-1..3` | L + E + W | FIFO, seeded buckets and `sched.pick` models proved; BPF body/SMP preemption open (N-1) |
| fault injection | `FLT-1..10` | L + D + CBMC | windows/count/pct/glob composition proved and refined (CBMC 14 + 8 + 29 + 14); per-event operational semantics N-8 |
| lockstep multi-node | `MUL-1..4` | L + E | Lean model + C++ vectors; `wb multi --verify` asserts sim = socket; N-9 closed |
| snapshots and time travel | `SNP-1..4`, `EFF-6`, `IO-1` | L + E + W | model + QEMU `H_record == H0 == H1 == H2`; formal QEMU bridge N-5 |
| coverage exploration | `COV-1..4` | L + E | separation from blind and feedback purity proved; N-10 closed |
| oracle invariants | `ORC-1..4` | L + T + CBMC | five checkers refined (CBMC 7); callback bodies modelled; observation differential N-11 |
| eBPFOS components | `EBPF-1` | L + D + E | install/rollback/scope contracts proved; two-boot and 17.36–17.67× measured; N-12 closed |
| Kubernetes / Chaos Mesh compiler | K8s item | L + W + D | compiler total (141 CR vectors); real k3s operator e2e; N-13 closed |
| arm64 kernel route | arm64 item | L + D + E | parity 11/11 probe, 0.61× speed and identical hashes; N-14 closed |
| speed | measurement gate | E + W | x86 0.62× full / 0.39× light, arm64 0.61× / 0.66×, eBPFOS 17.36–17.67× — no proof obligation |
| A4 eBPF effect core | `TMR-1` | L + CBMC | `eff_core.h` refined against `VOp` (CBMC 22); N-15 closed |

## Raft demo: 3-node real HashiCorp Raft

```sh
make raft-demo
```

Three QEMU TCG guests run unmodified `github.com/hashicorp/raft v1.7.2` with the **default
Raft config** (no timeout overrides), gated by one shared virtual clock. The demo runs four
repetitions each of: no-fault baseline, deterministic leader crash after the eighth applied
command, and multiverse branch replay (all three guests `savevm` at `FAULT_READY`, then after
`loadvm` branch A skips the fault and branch B injects the crash). Measured on this Mac
(QEMU 11.1.2 TCG, seed 7, N=20, 20 ms slices) on 2027-01-01 — `raft-demo: PASS
wall=337.3s`:

```text
RAFT DEMO — 3 nodes, unmodified HashiCorp Raft v1.7.2, default config, seed=7, N=20
arm                      runs  nodes  cmd_hash           log_hash           state_hash
no-fault baseline           4  0,1,2  13bf853ff64d96b6   9e490feaa16bbdf2   a8a2ea79068cdb4e
leader crash at k8          4    1,2  4e543caff6c6ff3f   9bc848d8f8aa111d   a8a2ea79068cdb4e
multiverse branch A         4  0,1,2  13bf853ff64d96b6   9e490feaa16bbdf2   a8a2ea79068cdb4e
multiverse branch B         4    1,2  4e543caff6c6ff3f   9bc848d8f8aa111d   a8a2ea79068cdb4e
```

Full output, timing and the narration script are in [`docs/raft-demo.md`](docs/raft-demo.md);
the 2-node baseline and coordinator details are in [`cluster/raft/README.md`](cluster/raft/README.md).

## Kubernetes: a Chaos Mesh experiment as a deterministic run

`wb seed from-chaosmesh` compiles a Chaos Mesh experiment (`chaos-mesh.org/v1alpha1`) into a
`detsim-seed v1` file. v1.0 ships both the Helm Job chart and a `DeterministicRun` CRD with a
namespaced operator (`wb.dev/v1alpha1`) that turns a CR into a Job and writes the verdict into
`.status`:

```bash
docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .
helm install wb-run deploy/k8s/charts/wb-runner --set-file chaos=deploy/k8s/examples/io-fault.yaml \
  --set expectExit=3
kubectl get pod -l app.kubernetes.io/instance=wb-run \
  -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}'
# post-pointer-normalization entrypoint (see docs/k8s-e2e-egress-a.md):
# RESULT: MATCH plan=e651df868b6fbd44 trace-hash=5cf6cd7a78d694ad repeats=2
```

End-to-end on egress-a's k3s with the real `wb-runner:dev` image: the operator-created Job
pod completed `Succeeded`, `.status` reported `match: true, planHash: e651df868b6fbd44,
traceHash: 487f211334a69847` (v1.0 run; post-pointer-normalization the same entrypoint gives
`trace-hash=5cf6cd7a78d694ad`); an unsupported `IOChaos action: latency` returned
`RESULT: REFUSED` (exit 2) with a reason; `helm lint` is clean and the chart renders only a
ConfigMap + Job. The anchor that Chaos Mesh does not have — the syscall-sequence index — is
the annotation `wb.dev/at`. Anything the seed cannot express exactly (`percent != 100`,
`path`, IOChaos latency, PodChaos actions other than pod-kill, ...) is **refused** with a
reason instead of being approximated; details, including the `SYS_PTRACE` / Pod Security
constraint and `spec.nodeSelector`, are in [`deploy/k8s/README.md`](deploy/k8s/README.md),
[`deploy/operator/README.md`](deploy/operator/README.md) and
[`docs/k8s-e2e-egress-a.md`](docs/k8s-e2e-egress-a.md).

## What this can do today (measured)

- **Same-seed determinism regression** for unmodified Linux x86_64 binaries: virtual clock +
  seeded getrandom + ASLR off; two runs diff `MATCH` (`wb run`). `gettid`/`getpid` returns
  are logged as deterministic tracee ordinals in every mode (glibc calls `gettid` on every
  thread start); the virtual clock advances by the requested duration on `nanosleep` /
  `clock_nanosleep` (so TTL/expiry logic works while sleeps still complete instantly);
  multithreaded targets use `wb run --sched` (deterministic serial scheduler + follow).
- **Extensible oracle**: the five built-in invariants plus custom callbacks
  (`inv_register`/`inv_report`, up to 16 named invariants) and, for binaries without oracle
  hooks, lightweight assertions `wb oracle --expect-exit N --expect-output TEXT`
  (`--forbid-exit/--forbid-output/--args/--invariants FILE`). `wb covloop` exits non-zero
  when a target prints no `COV` lines instead of silently reporting `cov=0`.
- **First divergence** between two traces by syscall sequence (`wb diff`), with fault
  annotations (`FAULT=disk_errno`, `FAULT=net_loss`, `FAULT=virt_sleep`).
- **Fault injection** at an exact sequence point from the seed (**detsim-seed v1.1**): disk
  errno (EIO/ENOSPC/…, with `pct=` and `path=` glob), clock jump, net loss %, net delay ms,
  `proc.kill` (signal/count), `proc.pause` (`until=` window), `until=` windows on any event,
  and a cooperative serial scheduler (`sched.pick`). The parser is fail-closed (unknown token
  = exit 2 with line number); the same decisions are implemented in the kernel lane for x86_64
  and arm64 (`kernel/a4`, `kernel/arm64`, shared `shared/fault_core.h`), with identical
  fault-arm hashes on both architectures.
- **Snapshot branch compare** (`snapbranch`): checkpoint at event N (deterministic replay),
  clean branch matches the uninterrupted path, fault branch diverges, fault branch reproduces.
- **VM snapshot + time travel** (QEMU TCG, single vCPU): with the two-patch QEMU 8.2.2 build
  (`qemu/b/qemu-8.2.2-detsim-b.patch`), a deterministic record/replay run can `savevm`
  mid-run and `loadvm` to branch: measured `H_record == H0 == H1 == H2`
  (`qemu/snapshot-time-travel.md`).
- **QEMU device determinism**: timers (TSC/HPET/acpi_pm) 2/2 identical with icount; block
  needs a `blkreplay` wrapper, network needs `filter-replay`, serial/keyboard are automatic
  under rr. Trap: `-icount shift=10,sleep=off` + `rr=record` silently drops all async
  external input — use `shift=auto` or `sleep=on` with input devices (`qemu/devices.md`).
- **Invariant oracle library** (`oracle/src/inv.hpp`): attach to any C++ workload with 4 callbacks
  and get `INVARIANT <kind>` lines + one `INVSTAT` summary; validated against 5 mutant classes
  and a clean workload with 0 false positives.
- **Coverage-guided fault-plan exploration** (`wb covloop`): seed event-list mutation, site
  coverage + behavior-hash novelty (`covbh`), violating seed saved to disk.
- **Random fault-plan scan** (`wb scan --bin BIN --ops FILE --n 150 --rng 7`): tallies which
  invariants fire per plan (C++ port of the oracle scan).
- **Faster tracer path** (`fasttrace`, seccomp user-notif, 2.2× faster than ptrace) and a
  speed benchmark (`speedbench`).
- **Formal semantics** of the seed/effect-table model in Lean 4 (determinism, rollback,
  fork independence — zero `sorry`), the linear `EffectHandle` API, the seed grammar/hash,
  oracle invariants, clock/RNG/scheduler contracts, fault selection, lockstep, coverage
  separation, snapshots, eBPFOS contracts, cross-arch parity and the Chaos Mesh compiler;
  plus 10 CBMC code-level refinement harnesses over the shared C cores (see the proof matrix).
- **Kernel-level determinism** (manual, needs a kernel build): vDSO forced to the virtual
  clock, deterministic `getrandom`/`/dev/urandom`/`get_random_*` from a seed, and a
  FTLC-only sched_ext FIFO loader — proven on patched Linux 6.12.99 under QEMU/KVM.
- **Deterministic QEMU TCG profile (fallback only, hosts without KVM)**: `-icount shift=0,sleep=off,align=off` with fixed RTC,
  single thread, `clocksource=tsc`, `nokaslr`, cpu without rdrand/rdseed = 5/5 identical.
  On KVM hosts the microVM route below is the default.
- **MicroVM route (primary)**: Cloud Hypervisor v55.0 on KVM + the patched 6.12.99 kernel
  (vDSO→syscall, seeded RNG, raw-tracepoint clock, syscall-boundary `time()` hook,
  sleep-skip, sched_ext) runs the 500k bench at **0.40× host native** (2.50× faster than
  native), boots in 0.53 s, keeps the A4/TTL/MT pins and supports sparse snapshot/restore/fork
  (both branches equal the straight run), with virtio-blk and virtio-net verified
  (`docs/microvm-route.md`). The same kernel under QEMU+KVM measures 0.41× (full A4 stack
  at 0.62× native, light stack 0.39×) and QEMU TCG is the fallback for non-KVM hosts. — against 46.5–52.4× for ptrace and 23.4–26.9× for seccomp
  user-notif. The layer boundary (take over time/random/sched/timers/IO order; forward
  every other syscall to the real kernel; memory model stays hardware with single-vCPU
  serialisation) is in `speed/LAYERS.md`; launch template `qemu/kvm-deterministic-guest.sh`.
- **Real Raft, 3 nodes, 4/4 runs** (`make raft-demo`): unmodified HashiCorp Raft v1.7.2 in
  three QEMU guests on one shared clock — no-fault baseline, deterministic leader crash at
  applied index 8, and savevm/loadvm multiverse replay whose branches equal the two
  baselines (numbers above).
- **arm64 kernel determinism (Apple Silicon)**: the same stack ported to arm64 Linux 6.12.99
  running under QEMU `-M virt -accel hvf` (HVF, no TCG; boot ≈ 0.3 s, full run ≈ 0.8–1.5 s).
  The 4-thread A4 workload (`clock_gettime` + `gettimeofday` + `getrandom` + `times()`) gives
  **100/100 identical hash** for seed=1 (`ccaf76fe843c8580` — the same digest as x86), 20/20
  for seed=2 (`7324d7c671fed1c5`), TTL 100/100 `162380f3d28e8884`; dropping any of the seven
  pieces (vDSO patch, eBPF clock, eBPF getrandom, kernel RNG, fmod_ret time, timer effect,
  sched_ext) makes it nondeterministic. A 14-thread concurrent workload (`workload_mt.c`, 168
  events) with the SMP-safe seeded sched_ext (`detsched2.bpf.c`, 4 vCPUs) is **100/100** for
  seed 1 (`e26f6da95af64123`), seeds 2–4 differ, CFS is nondeterministic, and its interleaving
  order hash `oh` (`37788dc3beda20f5`) is byte-identical to x86 — the scheduler produces the
  same order on both architectures. Speed: **0.61× host native** full stack / 0.66× light
  (HVF, no `/dev/kvm`). The kernel fault-event engine runs on arm64 with fault-arm hashes
  identical to x86. Full parity table: [`docs/arm64-parity.md`](docs/arm64-parity.md);
  port differences: [`docs/arm64-port.md`](docs/arm64-port.md); recipe: `kernel/arm64/README.md`.

### arm64 — how to run

```sh
# 1. build the kernel (Linux arm64 box, e.g. OrbStack Ubuntu arm64; ~10 min full, ~1-2 min incremental)
#    linux-6.12.99 + kernel/arm64/src/apply_{rng,arm64_vdso,arm64_misc}_patch.cpp; see kernel/arm64/README.md
# 2. build the initramfs inside the arm64 Linux box (kernel/arm64/src/build_initrd.sh)
#    binaries: detsim_eff (detsim_eff_arm64.c), workload, workload_mt, scxrun, detsched.bpf.o,
#    t_clock, t_gtod, t_time — compiled with ftlc-a64-linux (scxrun links libbpf; detsched*.bpf.o clang-18 BPF)
# 3. on the Mac (QEMU 11.1.2 with hvf), from a dir holding Image + initrd.cpio.gz + run.sh:
./run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
./run.sh 1 13 1 1 1 0 workload       # full stack, seed 1 -> TRACE n=96 hash=ccaf76fe843c8580
./run.sh 1 13 1 1 4 2 workload_mt    # SMP seeded sched_ext, 4 vCPUs -> e26f6da95af64123 (oh 37788dc3beda20f5)
```

`-smp 1` is required for the plain single-DSQ FIFO (`detsched.bpf.c`, which only feeds
CPU0); use the SMP-safe `detsched2.bpf.c` (mode 0/2) for `-smp 2/4`. `./wb doctor` on an
arm64 host reports `platform` as expected for the userspace tracer and points at this route.

## Performance (measured)

KVM + patched-guest-kernel determinism vs host native (same FTLC `target bench`, 500k ops,
egress-a; details `speed/RESULTS.md`):

| arm | vs host native |
|---|---|
| **full A4 stack** with `mitigations=off pti=off` | **0.62×** — no slowdown |
| lightweight stack (mask 1) | **0.39×** |
| same full stack, default mitigations | 2.10× |
| ptrace tracer | 46.5–52.4× |
| seccomp user-notif | 23.4–26.9× |

eBPFOS 7.1.8 kernel-component layer (egress-b, AMD EPYC, nested KVM; SPEED10 + FIX) —
after the `no5lvl` workaround / `ptview-5level.patch` (`docs/ebpfos-5level.md`):

| workload | native → component | result |
|---|---|---|
| `examples/apache-fastpath` (per-netns receive fastpath), `no5lvl` | 20,485 → 361,984 serv/s | **17.67×**, p99 **6.61 → 0.141 ms**, fast-path share ≈ 1.0, byte-identical responses |
| same, patched 5-level kernel (no boot arg) | 22,621 → 392,651 serv/s | **17.36×**, p99 **5.75 → 0.116 ms** |
| syscall microbench, sleep-dominated (`nanosleep(1ms)` skipped) | 870 → 104,712 ops/s (fast_only) / 98,039 (fast_det) | **110–118×** (the 1 ms wait becomes 0) |
| syscall microbench, `fast_det` (deterministic clock/RNG/sleep/yield) | — | mix 1.24–1.42×, `getrandom` 1.67–1.68×, `clock_gettime` 1.10–1.25×, `time()` 0.93×, `sched_yield` 1.31–1.99× |
| `examples/redis-get` (kernel-cached 264 B reply) | — | publish/rollback ok (`no5lvl`); recorded speed only ~2.5× |

Determinism in the eBPFOS component layer: with the deterministic clock + SplitMix
`getrandom` + sleep/yield components published in one cgroup scope, two independent boots
produce a **byte-identical trace** (`rt=1700000000.000000000`, `mono=1000.123456789`,
same getrandom sequence); native and skip-only arms differ between boots; rollback restores
the real clock/RNG. Determinism is not an overhead here: the mix benchmark goes from 2.11 M
(bare aot kernel) to 3.23–3.70 M ops/s with the components on.

**Is 10× reachable?**

| workload | 10× reachable? | why |
|---|---|---|
| static HTTP / DNS answered in the kernel receive callback (per-netns fastpath) | **yes — 17.36–17.67× measured** | eBPFOS `apache-fastpath` after the `no5lvl` workaround / 5-level patch (was blocked by the `copy_table+0x8f` release bug, now fixed) |
| syscall microbench dominated by sleep / wait | **yes — 110–118×** | sleep/yield component returns 0 immediately (empty wait removed; deterministic L4 semantics, not the kernel doing less work) |
| Redis GET (kernel-cached small reply) | no (~2.5×) | even without the crash only ~2.4–2.5× is recorded |
| syscall microbench dominated by clock / rand / time | no (1.1–1.7×) | those syscalls are already ~80–260 ns; specialisation saves about half |
| compute-bound workload | no | the kernel hot path is not the bottleneck |

The earlier SPEED10 conclusion ("10× HTTP/Redis unmeasurable — blocked by a release bug")
is superseded: the bug's root cause is the 5-level `ptview.c` walk and the workaround/fix
above restores the HTTP 10× arm.

## What this cannot do (honest gaps)

- **Snapshot/time travel is VM-level and single-vCPU only.** Patched QEMU 8.2.2 does
  record/replay `savevm`/`loadvm` (`H_record == H0 == H1 == H2`), but it needs a self-built
  QEMU with the two patches (`qemu/b/qemu-8.2.2-detsim-b.patch`), `loadvm` must be sent
  after QMP `stop`, and it refuses `smp>1`. At the **userspace** level there is still no
  true memory snapshot: `snapbranch` is deterministic replay to event N, not a COW fork
  image or CRIU; the VM-level snapshot tree exists (`qemu/tree/detsim-tree`, `wb tree`: 4-node
  `boot → fork → leaf-a/leaf-b`, 4/4 verify, leaf replay/direct MATCH) but there is no UI and
  no userspace branch manager.
  Stock QEMU `savevm` under record/replay is still refused (`replay_can_snapshot()` false
  while async events are pending).
- **No SMP determinism.** QEMU record/replay refuses `smp>1`; the serial scheduler in
  `tracesample` is cooperative (precise only for value-checked futex waits, 50 ms watchdog
  for other blocking syscalls). Multi-threaded interleavings are recorded, not controlled:
  a multithreaded target needs `wb run --sched` (pilot finding: without it the default
  free-running mode diverges on the first uncontrolled interleaving, and even with it the
  guarantee covers value-checked futex waits, not poll/epoll/signal order).
- **Workload-owned paths outside the sandbox are the workload's responsibility.** A target
  that keeps state in an absolute path such as `/tmp/pcache-data` can still diverge between
  repetitions (pilot gap 9); `--cwd` only relocates relative paths, so the target must clean
  up or place its files inside the run directory. `wb run` now creates a unique outdir per
  invocation and `--fresh-cwd` gives each repetition a fresh working directory; `wb oracle`
  also runs each invocation in a fresh working directory.
- **vDSO clock reads need a patched kernel.** eBPF has no vDSO hook: on a stock kernel a
  glibc binary keeps reading real time. The kernel patch (`arch_vdso_clocksource_ok -> false`)
  works but means building Linux 6.12.99 yourself. Same for `fmod_ret` on `ktime_*` /
  `getrandom` (error-injection whitelist only has `__do_sys_ni_syscall` on stock 6.8).
- **A3 does not intercept RDRAND/RDSEED** (`arch_get_random_*`); boot with `nokaslr
  random.trust_cpu=off` for full kernel RNG determinism.
- **The userspace tracer is Linux x86_64 only** (ptrace + x86_64 syscall numbers). On macOS
  / arm64 hosts `wb` builds and the seed tooling works, but `wb run/oracle/covloop` need a
  Linux x86_64 box (egress-a / container / VM); arm64 has only the kernel-level route
  (`kernel/arm64/`). This was gap 5 of the [`pcache-proto pilot`](docs/pilot-pcache-proto.md).
- **eBPFOS 7.1.8 is an x86-64 kernel image with a 5-level paging bug.** The bundle crashes
  on any host that boots LA57 (`copy_table+0x8f` in `ptview.c`); use `no5lvl` (or the
  shipped `ptview-5level.patch`) — see `docs/ebpfos-5level.md`. The component layer is
  x86-64 only.
- **arm64 is the kernel route only; TCG/record-replay/eBPFOS are not ported.** The userspace
  `wb` tracer stays Linux x86_64 (ptrace + x86_64 syscall numbers). On arm64 the
  deterministic run is the self-built kernel under QEMU/HVF. Deferred on arm64: QEMU
  TCG+`-icount` virtual time, patched-QEMU record/replay + `savevm/loadvm` (HVF has no
  icount), and the eBPFOS 7.1.8 component layer (x86-64 image only). Speed is measured
  (0.61× full / 0.66× light). OrbStack's own kernel has no sched_ext, so the kernel must be
  built (~10 min). Details: `docs/arm64-parity.md`.
- **The kernel-lane fault engine is narrower than the ptrace lane.** On x86_64 and arm64 it
  covers `clock.jump`, `disk.errno`, `net.delay`, `net.loss`, `proc.kill` and `proc.pause`
  for up to 32 events, but `path=` glob filtering is refused (event skipped), `proc.kill` /
  `proc.pause` only target actor 0, negative clock jumps are not supported, `net.loss` on
  `sendmsg` falls through, and `clock.jump` shifts `clock_gettime`/`gettimeofday` but not the
  separate `time()` counter (see `kernel/a4/README.md`, `kernel/arm64/README.md`).
- **Coverage is site-level in the traced path**, not full basic-block coverage: KCOV is off
  in the box kernel, FTLC has no sancov, and DynamoRIO `drcov` cannot see the ptrace-traced
  child. `kvd3` has 38 explicit `COV(id)` sites; `covloop` rewards new ids or new behavior
  hashes. The DynamoRIO path (`covloop/src/covloop.cpp`) exists but needs DR installed.
- **Network faulting is syscall-boundary only** (sendto/recvfrom drop/delay, deterministic
  PRNG loss); no packet-level TCP model, no bandwidth/routing.
- **Kernel pieces are build-and-boot recipes**, not one-command installs: they need the
  egress-a style box with QEMU/KVM and a 6.12.99 kernel tree (lane A/B2 results were measured
  there; scripts still carry `/home/boxd/...` paths).
- **The oracle only covers single-threaded state invariants**; it cannot detect races or
  silent corruption that leaves all four callbacks identical.
- **Tracer overhead is real**: ptrace ~68× slower than native on the 6-syscall/op workload
  (~42 µs/event); seccomp user-notif ~32× slower. Not for throughput tests.

## Verification (local gates; CI is off)

GitHub Actions are disabled repo-wide by the owner: the workflow files stay in the tree as
templates, but no status check is a gate. The equivalent gates are local commands:

| gate | command | what it proves | last local result |
|---|---|---|---|
| Lean proof stack + differentials | `make formal` | `lake build` zero `sorry`, axiom audit, witnesses, C↔C++↔Lean differentials | `verify: ALL OK` (2027-01-01, 27 s; `golden` 199/199, parser 120/120, `ptrace_state` 800/800 + 500/500 globs, `compose` 60/60, `glob` 600/600) |
| CBMC code-level refinement | `WB_REQUIRE_CBMC=1 bash formal/cbmc/run.sh` | 10 shared-core refinement harnesses | 10/10 `VERIFICATION SUCCESSFUL`, 238 assertions (measured on egress-a, cbmc 5.95.1; see acceptance table) |
| userspace loop | `./demo.sh` | build + doctor + same-seed MATCH + fault + oracle + covloop, from a clean checkout | `demo: OK in 1s` (egress-a, 2027-01-01) |
| harness regression | `bash harness/tests/sanity.sh` | 25 tests incl. seed v1.1, strict parser, C=C++=wb hash | 25 passed, 0 failed (acceptance table) |
| observation-leak gate | `make leak-gate` | 10 minimal probes (PID/TID, `/proc`, random, clock, sockaddr, shm, pointers, cwd, threads, unused args): same seed twice | 10 passed, 0 failed (egress-a, 2027-01-01; `docs/leak-gate.md`) |
| Raft demo | `make raft-demo` | 3-node real Raft baseline/crash/multiverse, 4 runs each | PASS (numbers above) |
| C++ port compile check | `make port-check` | every ported tool (kernel patch appliers, QEMU drivers, operator, workloads) compiles with FTLC | 27/27 built (egress-a, FTLC 0.4.22, 2027-01-01) |
| multi-node lockstep | `make cluster-verify` / `make cluster-time-travel` / `./wb multi --verify` | sim = socket = QEMU guest hashes | N=2 10 ms `06fcc701db402c77` / `536227fbce5f38e5`, 100 ms time-travel `b2b18f948506aecf` / `c8bfd227930b75cd`, both PASS |
| host-specific tools (post-port) | see the doc notes | kernel appliers, TiDB/CPython/memcached workloads, eBPF/eBPFOS probes, operator | kernel appliers produced files byte-identical to the Python-patched 6.12.99 tree; TiDB v8.5.8 `hash=f374306a7193429b`/`d53af8a83f015af6`; memcached `CLIENT_DONE 2689367b`; CPython workload `wb run --sched` MATCH `1560ec11d0887c75`; probe3 same loaded types; eBPFOS `verify.sh` ALL PASS; operator verified on live k3s over HTTPS: CR `io-fault` → Job Complete → `Succeeded` with `13af225fcf727719`/`f062df27544f8efc` |
| acceptance | `docs/acceptance-v1.0.md` | spec §5 checked item by item | 10 PASS / 0 FAIL / 0 PARTIAL |

The portable workflow template is [`ci/world-balance.yml`](ci/world-balance.yml) (`wb install
--with-ci` copies it); its `WB_BUILD` / `WB_RUN` placeholders make the job fail until they
name your repository's own target, so a green run can only mean the repo's own binary was
built and traced. Kernel patches, QEMU/KVM/HVF, eBPFOS, snapshots and the arm64 kernel route
cannot run in hosted CI in any case; they are local recipes with results committed under
`kernel/*/results/`, `qemu/` and `docs/`.

## Roadmap

1. **Snapshot tree / branch manager**: the VM-level snapshot + time travel now works on
   patched QEMU 8.2.2 (single vCPU, `savevm`/`loadvm`), and `qemu/tree/detsim-tree`
   builds a named 4-node tree with reproducible leaves (`wb tree`); next is many named
   snapshots / parallel exploration, and, for the userspace tracer, a real checkpoint at a
   syscall boundary (`fork()` + COW or CRIU) instead of replay.
2. **Multi-thread determinism**: extend the cooperative serial scheduler to a full
   deterministic run-queue (futex waiters, poll/epoll ready order, signal delivery), or use
   sched_ext on ≥ 6.12 with the E2 loader as the kernel-side scheduler.
3. **Basic-block coverage in the traced child**: a deterministic runtime hook (explicit
   COV sites, or a compiler-inserted coverage pass) and KCOV when the kernel supports it.
4. **Kernel pieces as installable patches**: versioned patch sets for 6.12.x (vDSO +
   timekeeping, RNG, sched_ext), with a one-shot build script and a prebuilt initramfs test.
5. **Orchestration layer**: import a failing seed from CI as a regression test fixture;
   `wb bisect` over a seed file; JUnit output for CI dashboards.
6. **Network model**: packet-level fault plans in the seed format (`net.rule` events).

## Provenance

Built from `detsim` swarm handoffs (2026-12-31) and released as v1.0.0 on 2027-01-01
(`docs/release/release-notes-v1.0.0.md`). Raw evidence lives next to each component
(`harness/sanity-last.log`, `oracle/results/`, `kernel/*/results/`, `kernel/*/logs/`,
`formal/build.log`, `qemu/b2/results/`, `docs/acceptance-v1.0.md`). Measurements quoted
above are the lanes' own measured numbers on `egress-a` / `egress-b` (Linux 6.18 boxd,
QEMU 8.2.2) and this Mac (QEMU 11.1.2 TCG / Apple Silicon HVF); the userspace flow
(`wb doctor/run/oracle/covloop`) was re-run from a clean clone on 2027-01-01 for this
release.

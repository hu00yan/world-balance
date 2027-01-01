# world-balance v1.0 specification

Status: normative target, 2027-01-01.
This file is the top-level contract for what world-balance (alias `haschwalth`, the
`detsim` platform) **must** do at v1.0, and for how each behavior is justified. It
does not replace the evidence files under `docs/`, `formal/`, `kernel/`, `speed/`
and `qemu/`; it binds them together and names every open proof obligation.

Normative words: **MUST**, **MUST NOT**, **SHOULD**, **MAY**.
Each requirement has an ID (`DET-1`, `CLK-3`, …), an observable **Contract**, and a
**Boundary** that says where the guarantee stops. Section 4 maps every ID to its
proof means (Lean theorem, type-level model, runtime witness, differential test,
measurement) and lists the items that are *not yet proved*.

Reference material this spec builds on (do not duplicate, cite it):

| topic | file |
|---|---|
| deterministic effect model (Lean) | `formal/Detsim.lean`, `formal/README.md` |
| seed format, canonical form, hash | `seed/SPEC.md`, `formal/Seed.lean` |
| oracle invariants | `docs/oracle-invariants.md`, `formal/Oracle.lean` |
| clock/RNG/scheduler contracts | `docs/interface-contracts.md`, `formal/{Clock,Rand,Sched}.lean` |
| takeover / forward / hardware boundary | `speed/LAYERS.md`, `speed/RESULTS.md` |
| kernel determinism components | `kernel/{laneA,a3,a4,arm64,ebpfos}/README.md`, `docs/arm64-parity.md` |
| QEMU determinism, snapshot, devices | `qemu/README.md`, `qemu/snapshot-time-travel.md`, `qemu/devices.md` |
| Kubernetes / Chaos Mesh path | `deploy/k8s/README.md` |
| user-land tracer, oracle, covloop | `harness/README.md`, `oracle/README.md`, `covloop/README.md` |
| real-repo pilot findings | `docs/pilot-pcache-proto.md` |

---

## 1. Model and terms

- **Run** — one invocation of a workload with fixed binary, argv, environment, cwd,
  input files, seed number `N`, seed plan `P` (a `detsim-seed v1` event list), and
  **lane**: `ptrace`, `seccomp_notif`, `inproc`, `kernel-x86`, `kernel-arm64`,
  `ebpfos`, or `multi`.
- **Effect point** — any point where the environment supplies a value that is not a
  pure function of the program: clock read, random read, scheduling choice, timer
  expiration, I/O completion, external input, or an injected fault decision.
- **Oracle** — `O : Nat → Ans`, the answer at effect index `i`. Under the kernel
  lanes the oracle is computed from the seed by the clock/RNG/scheduler components;
  under the userspace lanes the effect answers are recorded in the trace and can be
  replayed from the **effect table** `tbl : List Ans`.
- **Trace** — the canonical event stream of a run, headed by
  `# detsim-trace v1 seed=<n> plan=<16-hex> lane=<lane>`, one line per syscall/effect
  with a deterministic ordinal, canonical values, and the return value. The **trace
  hash** is FNV-1a 64 over the canonical event lines.
- **Seed plan** — `detsim-seed v1` text: header `seed=<n>`, one event per line,
  canonical text sorted by `(at, canonical line)`, FNV-1a 64 hash.
- **Snapshot** — a `(state, effect-table length)` pair at an effect boundary. On the
  VM lane it is QEMU vmstate + replay position; on the userspace lane `snapbranch`
  is deterministic replay to event `N` (not a memory image).
- **Branch** — an independent continuation from a snapshot with its own oracle/seed.
- **Node** — one member of a multi-node lockstep run (`multi` lane).

The execution model is the one in `formal/Detsim.lean`: a state `S` changes only through
`Core.req : S → Option Eff` and `Core.adv : S → Eff → Ans → S`; an oracle supplies the
answer at the next effect index; the configuration carries `(st, tbl)` with
`tbl.length` as the next index.

---

## 2. Behavioural specification

### 2.1 Determinism

| ID | Contract | Boundary |
|---|---|---|
| **DET-1** | For a fixed workload, argv, env, cwd, input files, seed plan and lane, two runs MUST produce the same event sequence, same values, same exit status, and the same trace hash. The conformance workload (`workload.c`, seed 1) MUST give 100/100 runs with one hash (`ccaf76fe843c8580`); the multi-thread workload MUST give 100/100 one hash (`e26f6da95af64123`). | Determinism is relative to the declared lane, CPU feature mask, ASLR-off, storage/network configuration and scheduler policy. It is not a claim about arbitrary host state, real external network, or random wall-clock scheduling. |
| **DET-2** | The seed MUST be observable: workloads that read any seeded source (clock, RNG, scheduler choice) MUST produce a different trace when the seed changes. Seed 1 vs seed 2 MUST differ (`ccaf76fe843c8580` vs `7324d7c671fed1c5` on the A4 workload; arm64 seeds 2–4 differ). | A workload that consumes no seeded source may legitimately be seed-invariant. |
| **DET-3** | Replaying a recorded effect table MUST reproduce the live run step for step, and the same API call sequence MUST produce the same observable semantics across lanes (in-process, ptrace, kernel, eBPFOS) under the shared contracts of §2.3. | Different architectures may use different concrete stream values; cross-arch equality is the contract-level parity in DET-4 and the order hash in SCH-2, not byte equality of arbitrary traces. |
| **DET-4** | Cross-arch parity: for the same seed, the virtual clock values, seeded RNG stream and dispatch order MUST match the formal contract; the A4 conformance workload MUST produce the same digest on x86_64 and arm64 (`ccaf76fe843c8580`, seed 1; `7324d7c671fed1c5`, seed 2); the SMP scheduler interleaving order hash `oh` MUST match between architectures (`37788dc3beda20f5` for seed 1, mode 2). | Full event-output trace equality for the shared-source parity workload `parity_workload.c` is also measured: same hash `69e27bee710b00d1` (seed 1) / `e64a1c6bb6130ce8` (seed 2) on x86_64 and arm64. Only the listed conformance workloads and order hash are pinned; `ArchParity.lean` proves visible clock/RNG/scheduler equality and records the uncovered `time()`/`times()` surface (N-3). |
| **DET-5** | Traces MUST NOT contain nondeterministic fields: PID/TID values are replaced by 1-based tracee ordinals, synthetic child ids are deterministic, virtual time is recorded, raw pointer-valued syscall arguments (stack/heap/mmap addresses) are normalized to `ptr`, pointer-valued returns (`mmap`/`brk`/`mremap`/`shmat`) to the fixed sentinel, absolute path arguments (execve/open/openat/unlink targets) are reduced to their basename and the tracee cwd to `<cwd>`, PID/TID syscall returns are virtualized to tracee ordinals, `getrandom` short reads are normalized to the requested length, `/dev/urandom` reads come from the deterministic PRNG, `/proc/meminfo` read digests are omitted, `AF_UNIX` sockaddr digests stop at the path NUL, SysV shm ids are virtualized to run-local ids, and the trace header always names the seed plan hash. A trace-matched target whose exit status is non-zero is a `wb run` failure unless `--expect-exit N` declares it. The canonical seed hash MUST be C++ = Python = Lean. | Workload-owned absolute paths outside the sandbox (e.g. shared `/tmp` state) are the workload's responsibility and are called out as a pilot gap, not silently hidden. |

### 2.2 Effect semantics: suspend, fork, rollback, linearity

| ID | Contract | Boundary |
|---|---|---|
| **EFF-1** | Every effect point consumes exactly one fresh index: at effect index `i` the engine reads `O i`, advances state with that answer, and appends it to the table. The table length after `n` steps is the starting length plus the number of non-halted effect points; a halted core consumes none. No answer is reused or skipped. | Formally proved for the abstract `Core` interface and the linear handle (`handle_eff1_consume_some`/`none`, `handle_eff5_index_fresh`); the concrete C/C++/BPF handlers are linked by tests and witnesses (N-1). |
| **EFF-2** | Suspend/resume: running `n` effect points, stopping, and resuming for `d` points MUST be identical to one uninterrupted `n+d` run (same terminal state and table). Suspension is at effect boundaries and does not leak effects. | The model treats suspension as partial execution; it does not model OS-level process freezing or unrelated threads. |
| **EFF-3** | Rollback: restoring a snapshot `(st₀, tbl₀.length)` MUST restore the exact state and truncate the effect table to the snapshot length. Answers discarded past the snapshot MUST be gone: the next effect uses index `tbl₀.length` and a different oracle from that point MUST NOT observe or reuse discarded answers. | Snapshot must be taken at an effect boundary. On the VM lane rollback re-executes from the saved replay position; it is not a COW memory image. |
| **EFF-4** | Fork/COW branches: duplicating a snapshot into two branches MUST give each branch its own state and its own effect table. Branch trajectories are independent of each other and equal to their solo runs; interleaving two branches commutes; same-seed twins stay equal. | Branch means a separate continuation (separate VM/process) from the same snapshot. Sharing a global table or any live state between branches is a bug (the model contains an explicit witness for it). |
| **EFF-5** | Linear effect accounting: across suspend, fork and rollback, each effect index is consumed at most once in a branch, rollback truncates, and the trace's effect sequence is contiguous. | Enforced by the move-only `wb::EffectHandle` API (`src/wb/effect_handle.hpp`: deleted copy, rvalue-consuming `consume`/`suspend`/`fork`/`rollback`, compile-fail tests in `tests/linear_effect_neg_*.cpp`) and proved in `formal/EffectHandle.lean` (`handle_eff5_linear_step`, `handle_eff5_rollback_discards`; EFF-1..6 correspondences). |
| **EFF-6** | A snapshot MUST be a value that can be captured, restored and replayed: `restore (capture σ₀) (run σ n) = σ₀`; a captured snapshot replayed with the recorded table must yield the same branch hash. | The userspace `snapbranch` is deterministic replay to event `N`, not an OS memory snapshot; the VM snapshot is single-vCPU and state + replay position. |

### 2.3 Takeover contract: clock, RNG, scheduling, timers, I/O order

The control boundary is fixed by `speed/LAYERS.md`: **we take over** time, randomness,
scheduling/wakeup order, interrupts/timers, I/O completion order and external input
(L1–L5, L9); **we forward** every other syscall, the filesystem, the network stack
and process lifecycle to the real guest Linux kernel untouched (L6–L8); **hardware
owns** memory ordering, atomics, cache coherence and speculation (L10–L11), handled by
single-vCPU serialisation rather than by rewriting the memory model.

#### Clocks

| ID | Contract | Boundary |
|---|---|---|
| **CLK-1** | Every clock read satisfies `ClockContract epoch=1700000000 gran=1000000 maxStep=1000000`: valid timespec (`0 ≤ nsec < 10^9`), non-decreasing per clock id, step ≤ 1 ms per read, multiple of 1 ms, epoch floor ≥ 1700000000 (2023-11-14T22:13:20Z), and `CLOCK_REALTIME ≥ CLOCK_MONOTONIC` at the same observation. Virtual clock: `ticks = seed*1e6 + n` (one increment per read), `sec = 1700000000 + ticks/1000`, `nsec = (ticks % 1000)*1e6`; `time()` hook equals the epoch plus `seed*1000 + n`. | The base counter contract is proved; `clock.jump`/`net.delay`/sleep-skip/until-window moves extend it in `DetsimClock.VOp`, with CBMC refinement of `shared/vclock_core.h` (17/17, concrete cases) and the TTL step proofs. Independent REALTIME/MONOTONIC pairs, a full timer queue and `timerfd` remain open (N-4). A negative `clock.jump` is the only sanctioned break of monotonicity. |
| **CLK-2** | libc/glibc must not bypass the takeover: vDSO reads MUST be forced back to the syscall path (x86: `arch_vdso_clocksource_ok()→false` + `__vdso_time` fallback; arm64: `VDSO_CLOCKMODE_NONE`; eBPFOS: `vdso_k_time_data` `clock_mode=NONE` or `vdso=0`). Inside the deterministic scope, raw syscalls and libc calls MUST return the virtual clock; outside the scope and after rollback the real clock MUST return. | The eBPFOS vvar write is a global side effect, but out-of-scope processes still fall back to the normal syscall and read real time. Direct user-space reads of `CNTVCT_EL0`/`rdtsc` are handled by the CPU/vDSO configuration; they are not hookable from eBPF. |
| **CLK-3** | All supported time surfaces MUST be hooked: `clock_gettime` (all clock ids), `gettimeofday`, `time` (x86) / `times` (arm64), `nanosleep`, `clock_nanosleep` (relative and `TIMER_ABSTIME`), and in v1.0 `timerfd`/POSIX timer expiries. `gettimeofday` uses `tv_sec`/`tv_usec` from the same virtual counter. | `updatesyscall`/inlined `ktime_*` helpers are not individual switchable entries; the syscall boundary is the contract surface. Per-CPU/32-bit compat paths and wall-clock-coarse precision are not guaranteed. |

#### Randomness

| ID | Contract | Boundary |
|---|---|---|
| **RNG-1** | `RandContract`: every `getrandom(2)`/`getentropy` call returns exactly the requested byte count; same `(seed, length, call sequence)` replays to the same bytes; the per-task SplitMix64 stream strictly advances its counter on non-empty reads; seed change changes the stream; `getrandom`, `/dev/urandom` and `get_random_*` share the seeded stream. The output is observer-admissible (values arbitrary; no uniqueness promised). | No cryptographic unpredictability requirement; repeats are allowed. RDRAND/RDSEED are masked at the CPU/QEMU level, not intercepted in software. The eBPFOS getrandom component caps a single call at 4096 bytes and returns `-EINVAL` above it. Per-task/fork key derivation (`create`, `fork`, child ctr reset, parent forkSeq) and arm64=x86 fill reuse are modelled in `RngTask.lean`; the arm64 vDSO/CPUID and 4096-cap implementation detail remain N-7 residuals. |

#### Scheduling and wake-up order

| ID | Contract | Boundary |
|---|---|---|
| **SCH-1** | Single-queue FIFO scheduler (`sched_ext`, `SCX_SLICE_INF`): `select_cpu→0`, enqueue at tail, dispatch from head, no timer preemption. It MUST preserve every pending task (no lost wakeup), MUST eventually dispatch every runnable task (no starvation), position `k` runs at tick `k+1`, and dispatch order MUST equal enqueue order and be seed-independent. | Proved for the single-FIFO model only; C/BPF refinement is N-1. This is a cooperative/serial model, not a general SMP SMT scheduler. |
| **SCH-2** | SMP seeded scheduler (`detsched2.bpf.c`, mode 2, seeded buckets, 4 vCPUs) MUST be deterministic: 100/100 one digest on the 14-thread workload, different seeds produce different digests, mode 1 (LIFO) is rejected, CFS without `sched_ext` is nondeterministic, and the per-run interleaving order hash `oh` MUST equal x86. Mode 0 (plain FIFO) is deterministic for `-smp 1`. | Kernel bucket scheduler and wait-queue order are modelled/proved in `SchedBucket.lean` (N-6); BPF body refinement (`task_prio`) and SMP preemption remain open. `detsched.bpf.c` (single DSQ) is `-smp 1` only. |
| **SCH-3** | Userspace scheduler: `wb run --sched` MUST serialise tracees deterministically (follow mode) and expose `sched.pick at= actor=` to choose the tracee ordinal at a decision point. Futex waits, poll/epoll readiness order and signal delivery MUST be deterministically ordered in v1.0. Main `99c1250` rewrote the serial scheduler: wait only on the selected pid, deterministic parked-stop polling by ordinal, and static `sched.pick` plans; nginx 4-GET serving (335 events) and Redis SET/SAVE/AOF/SHUTDOWN serving (756 events) both MATCH. Futex and regular-syscall readiness remain measured under a 50 ms parked watchdog boundary. | `SchedPick.lean` proves cursor rotation fairness (`rr_fair`, `rr_fair_covers`, `rrRot_succ`, `pickSeq_eq_take`), forced `sched.pick`/fallthrough (`pickF_forced`, `pickF_falls_through`), determinism, and `task_prio` folding refinement (`diff_task_prio.py` 5+3 vectors). Open: poll/epoll readiness order model, signal delivery, futex-park race formalisation, C `serial_pick` loop refinement. |

#### Timers and interrupt order

| ID | Contract | Boundary |
|---|---|---|
| **TMR-1** | A relative `nanosleep`/`clock_nanosleep` MUST return 0 immediately and advance the virtual clock by the requested duration; an absolute sleep MUST advance to its deadline. A sleep MUST NOT block real time, and TTL/expiry logic must observe the advanced clock. On the kernel lane the sleep-skip effect advances the virtual clock (x86 and arm64: kprobe + `bpf_override_return(0)` + shared virtual-clock advance; TTL workload 100/100 seed1 `162380f3d28e8884`, seed2 `a10eb6fe43382b10`). | Real APIC/hrtimer interrupts may still fire; they MUST NOT change observable scheduling order (single vCPU + `SCX_SLICE_INF` + no real sleep durations). |
| **TMR-2** | v1.0 timer surface: `timerfd` and POSIX interval timers MUST expire at deterministic virtual deadlines, ordered by `(deadline, insertion tie-break)`; expiry MUST be an effect point and MUST be recorded/replayable. | There is no proof of the timer queue yet (N-4); the current measured guarantee is only that sleep skipping does not affect observable order. True interrupt latency/reordering is not modelled. |

#### I/O completion order and external input

| ID | Contract | Boundary |
|---|---|---|
| **IO-1** | Every I/O completion and external input MUST enter the model as an effect point, and the same run MUST see the same completion order and bytes. In the guest: storage is RAM/initramfs or replayed block (`blkreplay`), network is loopback or replayed (`filter-replay`), serial/keyboard input is recorded/replayed under record/replay. QEMU deterministic profile: fixed RTC, single-threaded TCG (or single vCPU KVM), `-nodefaults`, `-cpu qemu64,-rdrand,-rdseed` (or CPU masking), `clocksource=tsc`, `nokaslr`, `random.trust_cpu=off`. | Real virtio devices require a replay wrapper; the current network fault model is syscall-boundary only (no packet-level TCP model, no bandwidth/routing). Async I/O ordering is proved only by measurement (IO-1 = E, N-5). |
| **IO-2** | CPU-visible nondeterminism MUST be removed: ASLR off, PID allocation deterministic (virtualised ordinals), RDRAND/RDSEED masked, TSC pinned to the virtual clock, `random.trust_cpu=off`, no host-time RTC. | Hardware memory model, atomics and speculation are explicitly out of scope; single-vCPU serialisation is the mechanism. The `rdtsc` instruction itself needs QEMU/CPU masking; it is not an eBPF hook point. |

### 2.4 Fault injection (`detsim-seed v1.1`)

General rules:

- Every fault event is anchored at a **syscall-sequence index** `at=<seq>`, never wall time.
  Any event MAY carry `until=<seq>` to close its window `[at, until)`.
- The parser MUST be **fail-closed**: an unknown op, an unknown token, an invalid value
  or a malformed line is a parse error (exit 2 with line number); it MUST NOT silently
  drop a field. Two semantically different seeds MUST NOT canonicalise to the same text/hash.
- A percentage `pct` MUST be drawn from a pure deterministic function of `(seed, seq)`
  (e.g. `hash(seed, seq) % 100 < pct`) — not from a mutable global PRNG — so that a
  fault decision is reproducible from the seed alone.
- Every event that fires MUST be annotated in the trace (`# seed-event <canonical line>`
  and `FAULT=<kind>` on the affected syscall).

| ID | Event | Contract | Boundary |
|---|---|---|---|
| **FLT-1** | `disk.errno at= errno= ops= count= [pct= path=]` | At/after `at`, matching file syscalls (bitmask: write/pwrite 1, fsync/fdatasync 2, open/openat 4, read/pread 8; default 15) MUST return `-errno` with no side effect. `count>0` limits firings, `0` = unlimited; the first matching event wins; stdio fds (0/1/2) are skipped. v1.0 adds `pct` and `path` (fd→path resolved from `open`). | Syscall-boundary only: no partial reads/writes, no kernel-internal filesystem error, no error injection inside the kernel beyond the syscall return. `ops` covers only the listed methods; other `IoMethod`s are refused. |
| **FLT-2** | `net.loss at= pct=` | From `at`, socket I/O draws a deterministic loss decision per call. On loss: `sendto` returns the byte count with the packet dropped, `sendmsg` returns 0, other socket ops return `-EAGAIN`; trace records `FAULT=net_loss`. The last matching event is active (or windowed by `until=`). | Syscall boundary only; no TCP retransmission/connection-level model; loss `pct` must be computed by the deterministic draw rule, not a shared PRNG. |
| **FLT-3** | `net.delay at= ms=` | From `at`, socket calls are delayed by `ms` **in virtual time**: the virtual clock MUST advance by `ms` and no wall-clock sleep may be injected. Implemented on main `7cefb19` (`harness/src/detsim_ptrace.c`: `virt_ns += ms`, trace `FAULT=net_delay advance_ns=...`). Trace records the delay. | Syscall-boundary only; no per-packet queue/bandwidth. Wall-clock timing tests are outside the contract. |
| **FLT-4** | `clock.jump at= ms=` | At the first sequence index `≥ at`, the virtual clock advances by exactly `ms` once (cumulative with previous jumps); subsequent readings are shifted; both REALTIME/MONOTONIC pairs shift; the effect does not consume an RNG draw. | A negative jump is allowed and is the sole exception to CLK-1 monotonicity; it must be recorded and tested. Does not alter already-issued values. |
| **FLT-5** | `proc.kill at= actor= signal= count=` | **v1.0 new.** At the named sequence point, deliver `signal` (default `SIGKILL`) to tracee ordinal `actor` (default 0 = root); `count=0` unlimited. SIGKILL terminates the tracee immediately at that point; other signals are delivered at the next deterministic boundary. Trace records `FAULT=proc_kill`, the signal and exit status. | Only tracees; kernel threads are not targets. Delivery interleaving with in-flight syscalls is fixed at the boundary and must be spelled out in the implementation. |
| **FLT-6** | `proc.pause at= actor= until=` | Optional in v1.0, required for PodChaos `pod-failure`: a tracee stops making progress in `[at, until)` and resumes deterministically. | Not required for the v1.0 definition of done unless the Kubernetes PodChaos path is enabled. |
| **FLT-7** | `sched.pick at= actor=` | At serial-scheduler decision point `at`, run tracee ordinal `actor` (implies follow/serial mode). | Only meaningful in the serial scheduler lane; ignored/flawed elsewhere. |
| **FLT-8** | `until=` window on any event | Events with `until` are active only for `at ≤ seq < until`; behavior outside the window returns to the previous active event. | Window boundaries are syscall indices, never wall clock durations. |
| **FLT-9** | Seed grammar and hash | Parser termination, token bounds (≤16 tokens/line, ≤128 events), canonical line fits 160 bytes, C-insertion-sort = Python `sorted`, C chunked hash = Python single-buffer hash, permutation of events does not change canonical order/hash. | Negative numeric fields are outside the contract; `effect.*` keeps an open `value` field. |
| **FLT-10** | Trace witness for faults | For every fired event the trace MUST show the canonical seed line and the syscall it hit; `count` firings MUST match the trace count. | Witness does not prove the semantic model; operational semantics per event are N-8. |

### 2.5 Multi-node lockstep (`multi` lane)

| ID | Contract | Boundary |
|---|---|---|
| **MUL-1** | N nodes share one logical clock; no node reads wall time. The scheduler advances to the next event ordered by `(virtual_ns, insertion tie-break)` up to a virtual horizon. | Logical-time simulation, not real threads on a real network. Socket transport is only an implementation of the same logical clock. |
| **MUL-2** | Each node has an RNG stream keyed by `(seed, node, domain)` using the same SplitMix64; the link model (delay/drop) is a pure function of `(seed, src, dst, packet)`. | No TCP-level semantics, no real packet capture; message identity is the simulated packet id. |
| **MUL-3** | Lockstep: for a fixed seed, two runs MUST produce byte-identical per-node trace hashes; a single-process N-node cluster and the socket-lockstep arm MUST produce the same per-node hashes; packet counts (sent/delivered/dropped) and step count MUST be identical. N=2 measured: 451 steps, 323 sent, 266 delivered, 57 dropped, hashes `b2b18f948506aecf` / `c8bfd227930b75cd`. | The v1.0 product form (`wb multi`) and the proof model are new (N-9); only the N=2 handoff experiment exists today. |
| **MUL-4** | No node may observe a message before its delivery event; a node crash/kill must be a deterministic event (same semantics as FLT-5 per actor). A divergence must stop with the first differing node/sequence. | Real network failure semantics are out of scope. |

### 2.6 Snapshot and time travel (`SNP`)

| ID | Contract | Boundary |
|---|---|---|
| **SNP-1** | With patched QEMU 8.2.2 (`qemu/b/qemu-8.2.2-detsim-b.patch`), a deterministic record/replay run MUST support `savevm`/`loadvm` inside PLAY: record `H_record`, continue to `H0`, load the snapshot and continue twice to `H1`, `H2`, and `H_record == H0 == H1 == H2`. `loadvm` is sent after QMP `stop`. The snapshot is VM state + replay position. | Single vCPU only (`smp>1` refused by QEMU); a block device (orphan qcow2) is required for vmstate; stock QEMU refuses `savevm` mid-run; requires the deterministic QEMU boot config. |
| **SNP-2** | Snapshot tree: nodes have `kind/parent/edge/hash`; a 4-node tree (boot → fork → leaf-a/leaf-b) MUST be reproducible across independent builds (`tree.json` sha256 identical), each leaf replay MUST match its recorded hash (`leaf-a`: `1471107946c40095…`, `leaf-b`: `0116bf502d00827e…`), and `wb` MUST expose build/verify/replay for the tree. | Current TREE handoff is a Go proof-of-concept; v1.0 requires it as a CLI feature. Branching re-executes from the replay offset; there is no COW memory tree or parallel multiverse UI. |
| **SNP-3** | Time travel MUST be deterministic: a branch loaded from any snapshot and replayed with the same inputs/events reaches its recorded hash. | Reverse debugging, arbitrary mid-instruction snapshots, and multi-vCPU snapshots are out of scope for v1.0 (arm64 snapshot is deferred; HVF has no icount). |
| **SNP-4** | Userspace snapshots: `snapbranch` checkpoint at event N, clean branch matches uninterrupted path, fault branch diverges, fault branch reproduces. | This is deterministic replay, not a memory snapshot; no CRIU/COW user-space image is required at v1.0. |

### 2.7 Coverage-guided exploration (`COV`)

| ID | Contract | Boundary |
|---|---|---|
| **COV-1** | Every candidate seed MUST be executed deterministically: the init seed is rerun and must match; feedback only selects the next seed and never changes the outcome of a run. A violating seed is saved and reproduces its violation in isolation. | Exploration is over fault plans / scheduler picks, not over arbitrary program inputs; coverage is a heuristic search signal, not a completeness proof. |
| **COV-2** | Coverage sources: userspace explicit `COV(id)` sites + behavior-hash novelty (`covbh`), and (v1.0) guest BBCOV translated-block/TB coverage from the QEMU TCG plugin, covering workload and guest kernel blocks. Arms `covbh` (new blocks OR new behavior hash) and `blind` must report `cov`, `corpus`, `behaviors`, `viol`. | Userspace ptrace lane still has site-level coverage only (no sancov/KCOV); BBCOV is TCG-only; shallow-search gain is not guaranteed (measured: blind can win at shallow depth). |
| **COV-3** | No silent pass: if the target prints no `COV` lines (or produces no measurable coverage), `wb covloop` MUST exit non-zero (3) with a clear message; `cov=0` must never be reported as success. | Applies to any target lacking instrumentation; the hint points at the lightweight oracle. |
| **COV-4** | The loop MUST emit a machine-readable result file (`cov`, `corpus`, `behaviors`, `viol`) and MUST keep the corpus deterministic for a fixed arm/seed stream. | No guarantee that all coverage ids are reachable or that any seed will be found. |

### 2.8 Oracle invariants (`ORC`)

| ID | Contract | Boundary |
|---|---|---|
| **ORC-1** | The five built-in invariants have fixed definitions over observed `(before, action, after)` triples (atomicity, durability, recovery_consistency, monotonicity, idempotence); `inv.hpp`/`inv.cpp` implement those exact predicates and report `INVARIANT`/`INVSTAT` with `checks`, `fires`. | Only these five are built in; the definitions are about the workload-provided observations, not general program correctness. |
| **ORC-2** | Checker soundness and completeness: for each invariant, `check* = true ↔ invariant`; the mutant matrix (`kvd2i_m0..m4`) fires the corresponding invariant, and clean `logq` fires none over 100 random plans. `wb oracle --expect K` MUST PASS iff K fires; `--forbid K` MUST PASS iff K does not fire. | A violation invisible in the workload's four callbacks is invisible to the oracle; single-threaded state invariants only; no race detection. |
| **ORC-3** | Extensibility: up to 16 named custom invariants via `inv_register`/`inv_report`; lightweight assertions `--expect-exit N`, `--forbid-exit N`, `--expect-output TEXT`, `--forbid-output TEXT`, `--invariants FILE`, `--args`. Custom names work with `--expect/--forbid`. | Custom registry/report/count and lightweight decisions are modelled in `formal/OracleCustom.lean` (`custom_report_*`, `custom_register_*`, `light_*`); callback bodies and the observation producer are modelled in `OracleCallbacks.lean`/`OracleProducer.lean` (ORC-4/N-11). |
| **ORC-4** | Deterministic replay coupling: recovery by replay is deterministic and idempotent (`recover (recover s) = recover s`); oracle observations are recorded in the trace so a FAIL is reproducible. | Not a proof of the concrete `sig()`/`durable_sig()`/`size()`/`recover()` bodies. |

---

## 3. v1.0 feature list

v1.0 is complete when **all** items below are delivered with their acceptance checks.
Items marked *exists* are on `main` and only need regression pinning; items marked
*new* are required work.

### 3.1 `wb` CLI and userspace tooling (FTLC-built, single binary)

Required command surface:

| command | contract / acceptance | state |
|---|---|---|
| `wb doctor [--build] [--json]` | checks runtime/platform/FTLC/binaries; ptrace self-test `MATCH`; READY exit 0 | exists |
| `wb build [--ftlc PATH]` | builds wb + harness + oracle + covloop with FTLC only (never gcc/clang) | exists |
| `wb seed new/show/hash/check/diff/mutate/frombytes/from-chaosmesh` | detsim-seed v1.1: strict fail-closed parser, canonical hash, new events `proc.kill` (+ optional `proc.pause`), `pct`/`path`/`disk.delay`/`until`; `from-chaosmesh` compiles Time/Network/IO/PodChaos or refuses | v1 base exists; v1.1 new |
| `wb run [--seed N|--seedfile F] [--repeat K] [--cwd DIR] [--fresh-cwd] [--expect-exit N] [--sched] [--trace-dir DIR]` | same seed twice = `MATCH`; PID/TID and pointer arguments virtualized/normalized by default; virtual sleep advance; multithreaded via `--sched`; each invocation gets a unique outdir and `--fresh-cwd` gives each repetition a fresh working dir; non-zero target exit fails unless `--expect-exit N` matches | exists (pilot fixes landed + tgstore gaps closed) |
| `wb diff [--first] [--ignore-pid] A.trace B.trace` | first divergence by syscall sequence with fault annotations | exists |
| `wb oracle ...` | five invariants + custom callbacks + lightweight assertions; `--expect/--forbid`; runs each invocation in a fresh working directory so relative-path state does not leak | exists (pilot fixes) |
| `wb scan` | random fault-plan scan with invariant tally | exists |
| `wb covloop` | covbh/blind arms; exit 3 on zero coverage; deterministic rerun | exists + BBCOV integration new |
| `wb install --into REPO [--with-skill] [--with-ci]` | copies only runtime (wb, harness, oracle, covloop, skills, ci) — no nested `.github`/kernel sources; CI template fails until repo target is set | exists; sparse install new |
| `wb multi` | N-node lockstep runner (single-process + socket transports), deterministic per-node trace hashes | new |
| `wb snapshot` / `wb tree build\|verify\|replay` | QEMU snapshot tree manager with tree.json content hash and replay verification | new (from TREE handoff) |
| `wb k8s` or controller binary | Kubernetes controller for `DeterministicRun` + generation tooling | new |
| exit codes | 0 = pass, 1 = test failure, 2 = usage/parse refusal, 3 = coverage missing | contract |

Portability: `wb` CLI, seed tooling, oracle, covloop MUST build and run on Linux
x86_64 and build on Linux arm64 (`ftlc-a64-linux`). The ptrace tracer lane stays
Linux x86_64 only; arm64 uses the kernel lane.

### 3.2 Kernel-level deterministic components (x86_64 and arm64)

Required components, all ablation-verified (removing any one makes the workload
nondeterministic):

- **vDSO bypass**: x86 `arch_vdso_clocksource_ok()→false` + `__vdso_time` fallback;
  arm64 `VDSO_CLOCKMODE_NONE` + `vgetrandom` syscall fallback.
- **Virtual clock**: x86 raw tracepoints for `clock_gettime` (228) and `gettimeofday`
  (96), arm64 sys_exit for 113 and 169 (using `orig_x0`); `time()` via fmod_ret
  `__x64_sys_time` and `times` via `__arm64_sys_times`.
- **Kernel RNG**: per-task SplitMix64 keyed by `detsim_rng.seed=`, covering
  `getrandom(2)`, `/dev/urandom`, `get_random_bytes`, `get_random_u{8,16,32,64}`;
  faster than the CRNG (measured −24% syscall / −90% `get_random_bytes`).
- **Sleep/timer effect**: kprobe + `bpf_override_return(0)` skip of `nanosleep`/`clock_nanosleep` that advances the virtual clock by the requested duration (relative) or to the deadline (absolute);
  timerfd/POSIX timer deterministic expiry.
- **sched_ext**: single-DSQ FIFO (`SCX_SLICE_INF`, `-smp 1`) and SMP seeded bucket
  scheduler (`detsched2.bpf.c`, mode 2, 4 vCPUs); mode 1 rejected.
- **CPU/config mask**: `nokaslr random.trust_cpu=off clocksource=tsc nowatchdog`,
  `rdrand/rdseed` hidden, `mitigations=off pti=off` as the measured winning config,
  ASLR off, deterministic PID allocation.
- **Speed**: full deterministic stack at **0.62× host native** (light stack 0.39×)
  with `mitigations=off pti=off`; no regression above 1.0× native.

Acceptance: A4 100/100 seed 1 (`ccaf76fe843c8580`), seed 2 20/20
(`7324d7c671fed1c5`), multi-thread 100/100 (`e26f6da95af64123`, order hash
`37788dc3beda20f5`), all ablations nondeterministic on both architectures.

### 3.3 WB kernel (world-balance kernel)

Deliver a pinned, reproducible deterministic guest kernel and recipe:

- Baseline Linux **6.12.99** (sha256
  `6a477222c132033381cda981eb0127f29fbcbba17e820283bc21290f8e408629`), with the
  versioned patch set: `apply_rng_patch.py`, x86 vDSO patch, arm64
  `apply_arm64_vdso_patch.py`/`apply_arm64_misc_patch.py`, Kconfig
  `SCHED_CLASS_EXT`, `BPF_SYSCALL`, `FUNCTION_ERROR_INJECTION`, `KPROBES`, BTF,
  `FTRACE_SYSCALLS`.
- **One-shot build script** for x86_64 and arm64 (no `/home/boxd/...` paths),
  producing `bzImage` / `Image`, initramfs with `detsim_eff`, `workload`,
  `workload_mt`, `scxrun`, schedulers, and a boot runner.
- **Command-line contract**: `ds.seed=<n> ds.mask=<bits> ds.scx=<0|1>
  ds.mode=<0|2> ds.wl=<workload> detsim_rng.seed=<n>`; mask bits fixed:
  1 = clock rawtp, 2 = rand rawtp, 4 = fmod_ret time, 8 = fmod_ret sleep skip.
- **Artifacts** carry sha256; kernel builds are reproducible from source + patch
  set; `wb doctor` reports whether the kernel lane is available.
- x86_64 runs on QEMU/KVM; arm64 runs on QEMU `-M virt -accel hvf` (boot ≈ 0.3 s,
  full run ≈ 0.8–1.5 s). Guest root is initramfs/RAM; loopback only.

### 3.4 eBPFOS 7.1.8 component layer (x86_64, version-locked)

Required components, each buildable as an eBPFOS component with a minimal custom
catalog and publishable per scope (cgroup/pid) with rollback:

- **Deterministic clock**: `__x64_sys_clock_gettime`, `__x64_sys_time`,
  `__x64_sys_gettimeofday` (vvar `vdso_k_time_data` `clock_mode=NONE` to force the
  syscall path; `vdso=0` as global fallback). Scope-in virtual, scope-out real,
  rollback restores real. Two independent boots MUST produce identical normalized
  observations.
- **Deterministic RNG**: `function:__x64_sys_getrandom` with SplitMix64 seed stream,
  fixed `flags & ~7` rejection, ≤4096 bytes per call, scope-isolated; two boots
  identical.
- **Deterministic scheduler/wait**: `__x64_sys_nanosleep` and `__x64_sys_sched_yield`
  components (nanosleep 50 ms → ~0.02 ms in scope, 50 ms out of scope; yield returns 0).
- **vDSO/vvar coverage** and the **`no5lvl` workaround / `ptview-5level.patch`** for
  the LA57 `copy_table+0x8f` bug, so 5-level hosts boot without a workaround.
- **One package command**: deterministic component bundle (clock + getrandom + sleep
  + yield) with one publish/rollback operation; component build uses the pinned
  clang-18/LLVM toolchain (research exception, not for our own C).
- Required v1.0 fixes: configurable clock pair (REALTIME/MONOTONIC), virtual sleep
  advance in the sleep component, coverage for `getrandom` > 4096-byte behavior.

Acceptance: two-boot normalized equality, in/out scope isolation, rollback
restoration, `no5lvl` + patched 5-level boot, `apache-fastpath` 17.36–17.67× (p99
6.61 → 0.141 ms) on the min workaround/patched kernel.

### 3.5 QEMU snapshot and time travel

- Ship the two-patch QEMU 8.2.2 build recipe (`qemu/b/qemu-8.2.2-detsim-b.patch`:
  `replay_can_snapshot()` in PLAY + kvmvapic TAPR skip), with the deterministic TCG
  config (`-icount`, fixed RTC, `clock:virt`, `-nodefaults`, no rdrand/rdseed,
  `blkreplay`/`filter-replay` as needed).
- `savevm`/`loadvm` in replay: `H_record == H0 == H1 == H2`, `loadvm` after QMP stop.
- **Snapshot tree**: names, parent/edge, content-addressed `tree.json`, build /
  verify / replay commands, 4-node fixture reproducibility (boot = fork =
  `9721294f6f3b984a…`; leaf-a `1471107946c40095…`; leaf-b `0116bf502d00827e…`),
  leaf replay < 1 s (`0.34 s`/`0.28 s` measured).
- Deterministic device rules documented (timers 2/2 with icount, block needs
  `blkreplay`, net needs `filter-replay`, serial/keyboard automatic under rr; the
  `sleep=off` + `rr=record` external-input-drop trap).
- Single vCPU; arm64 snapshot deferred to v1.1 (HVF lacks icount); no multiverse UI.

### 3.6 Kubernetes Job + CRD

- **`DeterministicRun` CRD** (`worldbalance.dev/v1alpha1`): fields for workload
  image/command/args/env/cwd, seed/seed file, Chaos Mesh CR reference (or embedded
  chaos spec), repeat count, optional invariants; annotations `wb.dev/at`,
  `wb.dev/seed`.
- **Controller** (namespaced, minimal): reconciles a `DeterministicRun` into a Job,
  watches termination message, updates `status` with `phase`, `planHash`,
  `traceHash`, `repeats`, `message`; same CR applied twice MUST give the same trace
  hash and `MATCH`.
- **Job** runs the wb-runner image (FTLC-built), compiles the Chaos CR to a seed,
  runs `wb run --repeat 2`, writes
  `RESULT: MATCH plan=… trace-hash=… repeats=2` (or `RESULT: REFUSED`, exit 2, with
  reason) to the termination log.
- **Chaos Mesh compiler** (`formal/ChaosMesh.lean` total decision function,
  `ChaosVectors.lean` 141 real-CR vector checks): TimeChaos, NetworkChaos
  loss/delay, IOChaos fault (including `percent`/`path`), PodChaos pod-kill
  (needs FLT-5 `proc.kill`), and
  `until` windows; unsupported fields MUST be refused with a listed reason, never
  approximated.
- **Helm chart** with CRD + RBAC + Job; security notes (`SYS_PTRACE` excluded from
  Pod Security `baseline`/`restricted`; no privileged daemon, no cluster-scoped
  role). End-to-end verified on a real cluster.

### 3.7 arm64

- Kernel determinism parity for all v1.0 kernel components: vDSO patch, raw-tp
  clock (113 + 169 with `orig_x0`), `times` fmod_ret, sleep skip + virtual advance,
  kernel RNG, sched_ext FIFO and seeded buckets (mode 2, 4 vCPUs), ablations.
- A4 100/100 (`ccaf76fe843c8580`), seed 2 20/20 (`7324d7c671fed1c5`), TTL
  workload 100/100 (`162380f3d28e8884`), seed 2 20/20 (`a10eb6fe43382b10`),
  multithread 100/100 (`e26f6da95af64123`) with the same order hash as x86; CFS
  nondeterministic; mode 1 rejected; TMR-1 sleep advance parity with x86.
- `wb` CLI, seed, oracle, covloop build with `ftlc-a64-linux`; `wb doctor` reports
  the arm64 route. QEMU/HVF runner recipe is part of the repo.
- Required new measurements: speed vs host native on arm64 (currently missing);
  arm64 test in CI (`ubuntu-24.04-arm`) covers the build and seed tooling.
- Explicitly not in v1.0 arm64 scope: QEMU TCG+icount lane, patched-QEMU
  snapshot/time-travel (HVF lacks icount), eBPFOS 7.1.8 (x86-64 image only).

### 3.8 Proof/quality gates

- `make formal` runs all Lean libraries (Detsim, Seed, Oracle, Clock, Rand, Sched),
  `seedhash`, `oracle-verify`, `contractsim`, axiom audit (no `sorryAx`, only
  `propext`/`Quot.sound`/`Classical.choice`), oracle witnesses, C/Python/Lean
  hash differential, and the semantic differential.
- GitHub Actions are disabled by the owner; the same gates run as local commands
  (`make formal`, `WB_REQUIRE_CBMC=1 bash formal/cbmc/run.sh`, `./demo.sh`,
  `harness/tests/sanity.sh`). The installed CI template fails until the repo's own
  build/target replaces the placeholder.
- `docs/spec.md` (this file) is the source of truth; §4.3 is the tracked list of
  unproved obligations and is updated with every change that adds or removes a
  proof.

---

## 4. Correctness strategy

Proof means used below:

- **L** — Lean 4 theorem in `formal/`, machine-checked, `make formal` green, no `sorry`.
- **T** — type-level / refinement guarantee: contract structures and refinement
  theorems (`ClockContract`, `RandContract`, the `Core` interface). A production-level
  linear-effect type system is **not yet** present (N-2).
- **W** — runtime assertion / witness: trace header and annotations, `FAULT=` /
  `# seed-event`, invariant witnesses, deterministic-rerun check, `cov=0` guard,
  `wb doctor` self-test.
- **D** — differential test: Lean model vs real kernel (`formal/diff`), C++/C/Python
  hash equality (`harness/tests/sanity.sh`, `diff_seed_hash.py`), x86 vs arm64
  order hash.
- **E** — repeated measurement / ablation (100/100, 20/20, 2 boots, 5/5 etc.).
- **N** — not yet proved; tracked in §4.3.

### 4.1 Requirement → proof matrix

| requirement | proof means | exact theorem / evidence | status |
|---|---|---|---|
| DET-1 same-seed determinism | L + E + W + N | `Detsim.runO_agree`, `Detsim.runO_add`, `Detsim.runT_replay`; 100/100 `ccaf76fe843c8580` (x86 A4, arm64); 100/100 `e26f6da95af64123` (MT); trace header/plan hash; runner self-check | model proved; implementation refinement N-1 |
| DET-2 seed sensitivity | E + N | seed 1 vs 2 hashes `ccaf76fe843c8580`/`7324d7c671fed1c5`; arm64 seeds 2–4 distinct; MT seeds differ | measured only; N-7 |
| DET-3 cross-lane replay | L + D | `Detsim.runT_replay`, `Detsim.runO_tblSpec`; `formal/diff/semantic_diff.py` (real kernel vs Lean models); `wb diff` | model proved; concrete handlers N-1 |
| DET-4 cross-arch parity | L + D + E | `ArchParity.lean`: `cross_arch_visible_equality`, `cross_arch_clock_contract`, `cross_arch_rng_contract`, `sched_order_x86_eq_arm64`, `covered_hooks_equal`, `hook_nr_x86_ne_arm64`, `time_surface_not_covered`; A4/MT digests and order hash equal on x86/arm64 | model proved; measured trace parity documented |
| DET-5 trace canonicality | L + D + W + CBMC | `Seed.fnv1a_toNat`, `fnv_chunks_eq`, `cSort_eq_pySort`, `pyCanon_perm`, `seedHashC_eq`, `parseLines_total`, `tokenAt_some_lt`, `cTokensOf_len`, `cParse_events_len`, `snprintfWrite_lt`, `canonLine_fits_160`; `SeedCore.coreCanonLine_refines`, `coreSort_refines`, `coreHash_refines`; CBMC `seed_core.h` 8/8 assertions (`VERIFICATION SUCCESSFUL`); `diff_seed_hash.py` 199/199; PID/TID ordinal virtualisation | canonical core code-level refined; trace-field virtualisation by tests |
| EFF-1 exact-once effect | L + T + W | `Detsim.effCount_len`, `runO_tblSpec`, `stepO_tblSpec`, `stepO_tbl_len_succ`; `Core` interface (`Detsim.Core`); trace contiguity | model + interface only; no type system N-2 |
| EFF-2 suspend/resume | L | `Detsim.runO_add` | proved |
| EFF-3 rollback | L | `Detsim.rollback_runO`, `rollback_tbl_len`, `rollback_drops_discarded`, `rollback_no_leak`, `restore_tbl_len`, `restore_capture` | proved for model; QEMU-realisation N-5 |
| EFF-4 fork independence | L | `Detsim.fork_independent`, `fork_commute`, `fork_twins`, `run0_b0/b1`, `run1_b0/b1` | proved for model; VM branch N-5 |
| EFF-5 linear accounting | L + N | `effCount_len`, `runO_tblSpec`; model witnesses (`Demo` wrong-table / wrong-rollback) | proved as predicate; type-level N-2 |
| EFF-6 snapshot semantics | E + W + N | `H_record == H0 == H1 == H2` (`qemu/snapshot-time-travel.md`); `TREE` 4/4 verify; `snapbranch` 4/4 | measured; formal link N-5 |
| CLK-1 clock contract | L + T + D + N | `ClockContract`; `vclock_contract`, `vclock_valid`, `vclock_strictMono`, `vclock_step_exact`, `vclock_granularity`, `vclock_epoch`, `vclock_delta_le`, `virtual_refines_contract`, `contract_monotonic/valid/step`, `real_and_virtual_same_contract`; semantic differential | base clock proved; extended surfaces N-4 |
| CLK-2 vDSO takeover | E + D + N | x86/arm64 vDSO patches; eBPFOS `vdso_k_time_data` clock_mode=0; two-boot equality; `vtime_eq_vclock_sec` for the time hook | empirical; libc path proof N-1/N-4 |
| CLK-3 time surfaces | L + E + N | `vclock`, `vtime_eq_vclock_sec`; gettimeofday/time/times hooks with measured 100/100; pilot TTL fix | extended surfaces N-4 |
| RNG-1 random contract | L + T + E + N | `RandContract`; `fill_length`, `fill_ctr_strict`, `vrand_contract`; `RngTask.lean`: `fork_parent_key`, `fork_parent_seq`, `fork_child_key`, `fork_child_ctr_zero`, `fork_streams_independent`, `arm64_x86_same_fill`; `ArchParity.cross_arch_rng_contract`; 3-boot identical | contract + fork/arch model proved; vDSO/cap residual N-7 |
| SCH-1 FIFO scheduler | L + E + N | `Sched.enqueue_mem`, `dispatch_preserves_pending`, `runDispatch_preserves_pending`, `fifo_no_starvation`, `fifo_position_dispatched`, `fifo_enqueue_order`, `fifo_seed_independent`, `fifo_deterministic`; 100/100 order hash | model proved; C/BPF N-1 |
| SCH-2 SMP seeded scheduler | L + E | `SchedBucket.lean`: `bucket_no_starvation`, `bucket_dispatches_all`, `wake_deterministic`, `wake_partition`; `ArchParity.sched_order_x86_eq_arm64`; mode 2 100/100; seeds 2–4 differ; order hash equal | model proved; BPF body/SMP preemption open |
| SCH-3 userspace scheduler | L + E + W | `SchedPick.lean`: `rr_fair`, `rr_fair_covers`, `rrRot_succ`, `pickSeq_eq_take`, `pickF_forced`, `pickF_falls_through`; `diff_task_prio.py` 5+3 vectors; `wb run --sched` MATCH; nginx 335-event and Redis 756-event serving runs MATCH (`99c1250`) | cursor/prio model proved; poll/signal/futex residual |
| TMR-1 sleep-skip / advance | L + E + W + CBMC | `vclock_step_exact`; `VOp.apply_mono`, `clockJump_advances`, `netDelay_advances`, `sleepRel_advances`, `sleepAbs_reaches_deadline`; CBMC `vclock_core.h` 17/17; ptrace virtual sleep advance; kernel kprobe+override sleep advance measured on x86 and arm64 (TTL 100/100 `162380f3d28e8884`, mask-21 negative) | kernel BPF body refinement N-4 |
| TMR-2 timer expiry | L + E | `dueStep_reaches`, `dueStep_minimal`, `ttl_dueStep_600`, `ttl_expires_within_600`, `windowActive_iff`, `TimerBefore_total`; sleep/yield eBPFOS component measured (0.02 ms in scope vs 50 ms out) | fixed-step timer/TTL ordering proved; full timer queue + `timerfd` still N-4 |
| EBPF-1 eBPFOS component contracts | L + D + E | `Ebpfos.ScopeState`; `install_idempotent`, `rollback_active_false`, `clock_installed_is_virtual`, `rng_installed_is_virtual`, `sleep_installed_advances`, `sleepAbs_installed_reaches`, `rollback_visible_equivalence`, `rollback_after_install_equivalence`, `outside_scope_native`, `ebpfos_clock_contract`, `ebpfos_rng_contract`, `ebpfos_sleep_matches_kernel_op`, `ebpfos_same_clock_and_rng_contracts`; two-boot and rollback measurements in README | installed/rollback/scope semantics proved; clock/RNG reuse the kernel `ClockContract`/`RandContract`; sleep uses the same `VOp` moves |
| EFF-API linear handle | L + D + E | `EffectHandle.lean`: `handle_eff1_consume_some`, `handle_eff1_consume_none`, `handle_eff5_index_fresh`, `handle_eff2_suspend_resume`, `handle_eff3_rollback_tbl`/`len`/`no_leak`, `handle_eff4_fork_twins`/`branch_table`, `handle_eff5_linear_step`, `handle_eff6_restore_capture`, `handle_stepO_agree`; C++ `EffectHandle` compile-time negative tests | effect handle operations correspond to EFF-1..6; production API is move-only and misuse fails to compile |
| IO-1 IO completion order | E + W + N | QEMU timers 2/2, block/net replay, serial logs; single-vCPU serialisation | empirical; model N-5/IO |
| IO-2 CPU nondeterminism removal | E + N | 5/5 identical TCG boot; A4 ablations; ASLR/PID/RDRAND masking; `nokaslr random.trust_cpu=off` | empirical; proof N-1 |
| FLT-1 disk.errno | L + E + W | mutant matrix + oracle scans; `FAULT=disk_errno`, `# seed-event`; pilot tests; `Fault.lean` `diskChoice_active` | pure selection proved; full N-8 semantics open |
| FLT-2 net.loss | L + E + W | seed + tracer implementation; `FAULT=net_loss`; `Fault.netLossChoice_active`; `pctFires` | pure selection/pct proved; N-8 composition open |
| FLT-3 net.delay | E + W + N | implemented on main `7cefb19`: virtual clock advance, no wall sleep; `harness/tests/sanity.sh` test 3c asserts `FAULT=net_delay advance_ns=10000000` and same-seed `MATCH` (17/17); trace annotation | implementation + regression test done; operational semantics proof N-8 |
| FLT-4 clock.jump | L + E + W | qemu/virtual clock tests; trace `seed-event clock.jump`; `Fault.diskChoice_active`/window lemmas | model partial; semantics N-8 |
| FLT-5 proc.kill | E + W + N | implemented in tracer + C/Python twins (`ba980d5`): `proc.kill at= actor= count= signal=`; `sanity.sh` test 14 (SIGKILL exit 137); `Fault.countAllows_*`; trace `FAULT=proc_kill` | implemented; count/window model partial N-8 |
| FLT-6 proc.pause | E + W + N | implemented in serial scheduler (`809e178`): `proc.pause at= actor= until=`; PodChaos pod-failure compiles; `Fault.inWindow_*` | implemented; model partial N-8 |
| FLT-7 sched.pick | E + W | serial scheduler tests (`sched_interleave.seed`; LOG ABAB…) | semantics N-8 |
| FLT-8 until window | L + E + W | `until=` window on disk/net/clock events; `sanity.sh` test 13; `Fault.inWindow_iff`, `inWindow_excludes_closed` | window model proved; composition N-8 |
| FLT-9 seed parser/hash | L + D + CBMC | `Seed.*` theorems (see DET-5); `SeedCore.*` bridge + CBMC `seed_core.h` 8/8; strict fail-closed parse; `diff_seed_hash.py` 199/199; `sanity.sh` test 10 hash parity | canonical/hash core code-level refined; parser implementation still differential |
| FLT-10 fault witness | W + N | trace annotations; count/fired assertion | runtime only |
| MUL-1..4 lockstep | L + E | `Lockstep.lean`: `node_random_deterministic`, `link_delay_deterministic`, `link_drop_deterministic`, `step_deterministic`, `run_same_seed`, `run_same_seed_state`, `run_add`, `time_travel_replay`, `time_travel_first_step`, `lockstep_vector_*`; `NodeModel.lean`: `node_vector_initial_state`, `node_vector_init_timer`, `node_vector_timer_state`, `node_vector_timer_wire`, `node_vector_msg_state`, `node_vector_msg_wire`; Go `lockstep_vectors_test.go` mirrors all vectors; `wb multi --verify` asserts single-process = socket lockstep per-node hashes in CI | full node state matched on vectors; socket/sim equivalence asserted by CLI; QEMU arm measured only |
| SNP-1 VM snapshot | E + W + N | `H_record == H0 == H1 == H2`; patched QEMU 8.2.2; QMP stop rule | measured; formal N-5 |
| SNP-2 snapshot tree | E + W + N | TREE 4/4 `tree.json` sha256; leaf replay 0.34/0.28 s; 3 independent builds | measured; proof N-5 |
| SNP-3 time travel | E | leaf replay MATCH | measured |
| SNP-4 userspace snapbranch | E | 4/4 snapbranch; clean branch matches, fault branch diverges | replay, not memory snapshot |
| COV-1 deterministic candidates | L + W + D | `Cov.cov_probe_deterministic`, `Cov.accept_feedback_pure`; init seed rerun check; deterministic rerun in covloop; save violating seed | model proved; coverage separation closed (N-10) |
| COV-2 coverage sources | L + E | `Cov.blind_never_reaches`, `Cov.guided_chain_reaches`, `Cov.guided_reaches_target`, `Cov.witness_separation`; empirical literals via `diff_cov_table.py`; covbh 38 ids vs blind 33, 6.5× behaviors; BBCOV TB counts (345 user blocks, ~4.5–6.3k kernel TBs) | finite model proved; heuristic bounds remain |
| COV-3 no silent pass | W | exit 3 when no `COV` lines (pilot fix) | implemented, regression test |
| COV-4 result file | W + L | JSON file; arm/seed deterministic; feedback purity (`accept_feedback_pure`) | implemented |
| ORC-1 definitions | L + T | `Oracle.Atomicity/Durability/RecoveryConsistency/Monotonicity/Idempotence` | proved definitions |
| ORC-2 sound/complete checker | L + E + CBMC | `checkAtomicity_iff`, `checkDurability_iff`, `checkRecoveryConsistency_iff`, `checkMonotonicity_iff`, `checkIdempotence_iff`, `witnesses_all`; `cFireAtomicity_refines`, `cFireDurability_refines`, `cFireRecovery_refines`, `cFireMonotonicity_refines`, `cFireIdempotence_refines`; CBMC `inv.cpp` 7/7 (VERIFICATION SUCCESSFUL); mutant matrix; clean scan | code-level refinement proved for the five decision predicates; workload callback bodies modelled in `OracleCallbacks.lean` |
| ORC-3 extensibility | L + E + N | `OracleCustom.lean`: `custom_report_ok`, `custom_report_fail`, `custom_register_cap`, `custom_register_add`, `custom_register_full`, `custom_report_member`, `custom_run_once`, `light_deterministic`, `light_expect_exit_mismatch`, `light_forbid_exit_hit`, `light_empty_passes`, `callback_observation_deterministic`; pilot PASS tests | custom/lightweight semantics proved at model level; callback bodies modelled in `OracleCallbacks.lean` |
| ORC-4 replay coupling | L | `DetsimOracle.replay_matches_live`, `recovery_deterministic`, `recoverByReplay_idempotent` | proved for model |
| K8s CRD/compiler | D + W + N | `wb seed from-chaosmesh` golden tests; refusal reasons; helm template; `deploy/operator` `DeterministicRun` CRD + controller creates ConfigMap + Job and reads verdict | compiler semantics N-13 |
| eBPFOS components | L + D + E + W | `Ebpfos.lean`: clock/RNG/sleep/scheduler contracts, `ebpfos_same_sched_contract_as_kernel`, `sched_installed_*`, `sched_rollback_*`; two-boot/rollback/17.36–17.67× measured | contracts proved; nightly pin deferred |
| arm64 parity | L + D + E | `ArchParity.lean` visible clock/RNG/scheduler equality; parity table checkmarks; same digests/order hash; trace hash `69e27bee710b00d1` 10/10 | speed not measured; `time()`/`times()` surface documented |
| speed | E + W | 0.62× full / 0.39× light / 2.10× default; ptrace 46.5–52.4×; seccomp 23.4–26.9×; 17.36–17.67× eBPFOS | measurement gate, no proof obligation |

### 4.2 Type-level and linear-effect status

- `ClockContract`, `RandContract` and the `Core` interface are **contract structures**
  in Lean; `virtual_refines_contract` and `real_and_virtual_same_contract` are the
  refinement proof at model level.
- The linear-effect property is stated and proved as an **accounting predicate**
  (`effCount_len`, `runO_tblSpec`) — not as an affine/one-shot type in the C++
  implementation. The production code still relies on conventions, runtime witnesses
  and tests for "exactly once".
- There is no F* / refinement-type implementation of the contracts in the repo yet.
  The intended v1.0 direction is a small refinement/linear token model (F* or Lean)
  for the effect-table API and clock/RNG/scheduler interfaces; this is N-2.

### 4.3 Not yet proved — the tracked gap list

Every item below is a **required** follow-up: no release may claim the corresponding
behavior as "proved" until the item is closed. Closing means the plan's done-condition
is in CI or in `make formal`.

| # | gap | affected requirements | plan → done condition |
|---|---|---|---|
| **N-1** | **Partial; tracer event-selection loops now wired.** Closed for `inv.cpp` (CBMC 7/7 + `OracleCore`), `seed/seed_core.h` (CBMC 8/8 + `SeedCore`), `shared/vclock_core.h` (CBMC 17/17 + `VOp`/`dueStep`), `shared/fault_core.h` (CBMC 14/14), `shared/trace_decide.h` (CBMC 28/28), and `shared/ptrace_state.h` (CBMC 13/13). `detsim_ptrace.c` now delegates clock.jump, net.loss/net.delay, disk.errno, proc.pause and proc.kill selection to `shared/ptrace_state.h` through `shared/ptrace_adapter.h`; Linux sanity 25/25. Per-tid kernel fault decisions now have `shared/kfault_core.h` aligned with `Fault.lean` and a CBMC harness (8/8 assertions, VERIFICATION SUCCESSFUL); x86_64 and arm64 `build_fault_prog` emit the window/count/pct checks through shared `shared/kfault_bpf_core.h` macros. Open: full ptrace scheduling body, kernel/BPF bytecode bodies and the remaining Lean↔C bridge beyond these pure cores. **Seed parser portion closed and machine-checked.** Seed grammar is generated from `seed/seed_grammar.table` into `shared/seed_grammar.h` and `seed/seed_grammar_gen.py`; the wb C++ parser, both C twins and the Python parser use that one table. `formal/SeedGrammar.lean` proves `accept_iff_grammar`; `formal/SeedGrammarTable.lean` checks all generated pairs by `native_decide`; `formal/cbmc/seed_grammar_refinement.cpp` holds 96 table assertions (CBMC: 0 of 122 failed, VERIFICATION SUCCESSFUL); 120-case parser differential remains as regression coverage. | DET-1, DET-3, DET-5, FLT-9, CLK-2, SCH-1, RNG-1, IO-2 | Extend the differential tests to call the C++ `wb seed` and C twin; add a witness mode that checks effect-index monotonicity/no-reuse/rollback at every effect point; bounded-model-check or prove the pure helpers (SplitMix64, FNV-1a, virtual clock arithmetic, canonicaliser) equivalent to Lean (CBMC/ESBMC or Lean-extracted spec). Done when every shared helper has a proof or bounded proof plus a CI differential. |
| **N-2** | **Closed for the three production paths.** `wb::EffectHandle` is move-only with rvalue-consuming `consume`/`suspend`/`fork`/`rollback`; copy/lvalue misuse fails to compile (negative tests in CI); `wb run`/`wb oracle` use `effect_seed.hpp`, harness uses `shared/effect_core.h`; `formal/EffectHandle.lean` proves EFF-1..6. Optional residual: an extracted/F* guarantee. | EFF-1, EFF-5 | Wire the linear handle through remaining production handlers and add generated/extracted checking if a stronger guarantee is needed. Done when every handler uses the API and the proof is in CI. |
| **N-3** | **Model closed; measured trace parity documented.** `formal/ArchParity.lean`: x86_64 and arm64 clock/RNG/scheduler wrappers proved to have equal visible semantics (`cross_arch_visible_equality`, `cross_arch_clock_contract`, `cross_arch_rng_contract`, `sched_order_x86_eq_arm64`, `covered_hooks_equal`), syscall-number differences unobservable (`hook_nr_x86_ne_arm64`), `time()`/`times()` exclusion recorded (`time_surface_not_covered`); measured full trace hash `69e27bee710b00d1` 10/10 on both arches (`docs/arm64-parity.md`). | DET-4, SCH-2, arm64 | Formalise the seeded bucket scheduler and the order hash function; prove dispatch order is independent of arch-specific data; add an x86 + arm64 CI job comparing `oh` for pinned seeds and the A4 digest. Done when the theorem exists and CI runs both arches. |
| **N-4** | **Partial.** `VOp` models jump/delay/sleep-skip/until windows; monotonicity, exact advances, half-open windows and TTL `dueStep` proved; CBMC refines `shared/vclock_core.h` (17/17). `shared/timerq_core.h` queue is wired into `detsim_ptrace.c` `virt_ns`; skipped sleeps arm timers and expiry emits a trace note (verified with `/bin/sleep`). Open: independent REALTIME/MONOTONIC, `timerfd`, per-CPU/compat paths. | CLK-1, CLK-2, CLK-3, TMR-1, TMR-2 | Extend `Clock.lean` to a `(rt, mono)` state and prove contract preservation with the negative-jump exception; model the full virtual timer queue ordered by `(deadline, insertion)` and prove expiry order; add differential probes for every syscall on x86 and arm64. Done when each surface has a theorem + differential test. |
| **N-5** | **Partial; QEMU tree bridge re-measured.** `formal/Snapshot.lean` models `Snap`, capture/restore, QEMU savevm/loadvm roundtrip, branch replay (`branch_replay`, `time_travel_snapshot`), snapshot fork independence and a FIFO IO queue (`io_fifo_order`). Re-ran the patched QEMU 8.2.2 tree bridge on detsim-box: `build` produced the pinned 4-node tree (`boot/fork/leaf-a/leaf-b` hashes), `verify` 4/4 identical, `replay leaf-a` and `direct leaf-a` MATCH. | EFF-3, EFF-4, EFF-6, IO-1, SNP-1..3 | Model snapshot as `{state, replay_pos}` and branch tree in Lean; prove restore+replay matches the original and branch independence; add I/O completion as oracle events in the model; keep the QEMU build-from-patch + H-equality harness as the executable bridge. Done when tree operations have theorems and `wb tree verify` runs in a KVM/QEMU CI job. |
| **N-6** | **Closed for the kernel bucket scheduler and the wait queue (Lean, `formal/SchedBucket.lean`).** `detsched2.bpf.c` mode 2: buckets ordered from cursor, `bucketOf = h seed t % 4`, dispatch pops next nonempty bucket and rotates it. Proved determinism/uniqueness of dispatch order, seed sensitivity, no lost task, progress + no starvation (`bucket_no_starvation`, `bucket_dispatches_all`), rotation/cyclic fairness, wait-queue FIFO wake order (`wake_deterministic`, `wake_partition`). **Tail:** `formal/SchedPick.lean` proves userspace `sched.pick` cursor rotation fairness (`rr_fair`, `rr_fair_covers`, `rrRot_succ`, `pickSeq_eq_take`), forced pick/fallthrough (`pickF_forced`, `pickF_falls_through`), determinism, and `task_prio` folding refinement (`diff_task_prio.py`, 5+3 vectors). **Open:** SMP preemption, poll/epoll readiness order, signal delivery, futex-park race, C `serial_pick` loop refinement. | SCH-2, SCH-3 | Model the seeded bucket round-robin in `Sched.lean`, prove determinism and no starvation; extend wait-queue/wakeup order and signal delivery; add `wb run --sched` conformance tests for each primitive. Done when both the kernel and userspace scheduler contracts have theorems. |
| **N-7** | **Closed for model witnesses (Lean `formal/VdsoRng.lean`).** arm64 vDSO getrandom dispatch explicit (`unpatched_cap_takes_cvdso`, `patched_always_syscall`, `patched_arm64_eq_x86`, `unpatched_enosys_guard`, `opaque_zero_differs_from_seeded`, `n7_arm64_patched_replays`); eBPFOS 4096 cap (`cap_exact_4096`, `cap_above_einval`, `cap_boundary_refuses_4097`, `cap_divergence`); kernel RNG patch body (`kernel_next64_matches_body`, `kernel_fill_length`, `kernel_fill_ctr_strict`, `gate_*`). Open: live arm64 vDSO differential probe, CBMC refinement of `detsim_rng_fill`. | RNG-1, DET-2 | Extend `Rand.lean` with task/node/domain keys, prove length/determinism/freshness per task and stream separation; add differential tests for fork/clone and the arm64 vDSO path; add a witness for the 4096 cap. Done when every path is covered and seed sensitivity has a theorem or an explicit counterexample check. |
| **N-8** | **Partial.** `formal/Fault.lean` proves half-open windows, `pctFires`/`roll` (FNV of little-endian seed/seq, matching `ds_fault_roll`), `countAllows` + `countAfter`, first/last active selection and per-kind composition (`diskChoice`, `netLossChoice`, `netDelayChoice`); `shared/fault_core.h` is wired into the tracer and CBMC-refined (14/14). Generated differential checks `ptrace_state.h` selection over 800 random plans including fired-state composition and 500 glob/path cases (`formal/diff/ptrace_state_diff.py`, `800/800` + `500/500`); a three-way C↔Python↔Lean composition differential covers proc/clock/sched/effect on the same plan (`formal/diff/compose_diff.py`, 60/60). `Fault.lean` now defines `globMatch`/`pathMatches` and `GlobVectors.lean` checks 600 C↔Lean path vectors by `native_decide`; no path-matching gap remains. | FLT-1..FLT-10, net.* | Define per-event state machines in Lean/F* (`at`, `until`, `count`, `pct = hash(seed,seq)`, `path` matching, last-matching-wins composition); prove the matching function fires exactly on selected ops/count/window; implement the C++/tracer path; add a model-vs-implementation differential on generated event/syscall sequences. Done when every event has a theorem and the differential is in CI. |
| **N-9** | **Closed (model + CLI); QEMU measured only.** `formal/Lockstep.lean` + `NodeModel.lean` match Go RNG/link/delay/drop/step/full node state vectors; `wb multi --verify` asserts single-process = socket-lockstep per-node hashes and runs in CI. QEMU guest/device equivalence remains measured. | MUL-1..4 | Add the N-node calendar/link/RNG model to Lean; prove same-seed trace determinism and single-process vs socket-lockstep equivalence; land `wb multi` with tests for N=2 and N=3. Done when the theorem exists and CI runs the CLI test. |
| **N-10** | **Closed (Lean, `formal/Cov.lean`).** Coverage-guided exploration separates from blind on a finite mutation-graph model: blind sees only `cov init ++ cov(child init)` so a target outside is never reached at any budget (`blind_never_reaches`); a chain of novel-witness behaviours at depth d is in the corpus after d sweeps (`guided_chain_reaches`, `guided_reaches_target`, budget `probeCount`); concrete depth-2 witness: guided 5 probes, blind never (`witness_separation`). COV-1: probe deterministic, accept decision pure in `(seen, cov cand)` (`cov_probe_deterministic`, `accept_feedback_pure`). Empirical lemmas over the recorded kvd3 covbh-vs-blind table kernel-checked and tied to covloop/README.md by `formal/diff_cov_table.py`. **Not proved:** probabilistic bounds, targets sharing behaviours with shallower seeds (measured blind-ahead at iter 10/100), loop termination, concrete C++ mutation operator. | COV-1..4 | Prove `run(seed)` is independent of the corpus and feedback is a pure selection function; add an assertion per iteration that the trace hash equals the solo run; keep `cov=0` exit-3 guard; document measured coverage bounds. Done when the separation theorem/witness and regression tests exist. |
| **N-11** | **Partial; callback bodies closed.** Five oracle checker decisions are proved (`OracleCore.lean` + CBMC 7/7); custom registry/report/count and lightweight decisions are modelled in `OracleCustom.lean`; callback bodies and their observation producer are modelled in `OracleCallbacks.lean`/`OracleProducer.lean` (ORC-3/ORC-4). Open: a generated observation differential between `inv.cpp` and `Oracle.lean` for every shipped workload. | ORC-1..4 | Define an observation-refinement contract per shipped workload; give `inv_register`/lightweight assertions a Lean definition and model; add a generated-observation differential between `inv.cpp` and `Oracle.lean`. Done when each shipped oracle has a callback contract and CI covers custom/lightweight paths. |
| **N-12** | **Closed for component contracts; nightly pin deferred (Actions disabled).** `Ebpfos.lean` proves clock/RNG/sleep/scheduler contracts with preconditions, visible effects and rollback equivalence, and the scheduler shares `SchedContract` with the kernel route (`ebpfos_same_sched_contract_as_kernel`, `sched_installed_*`, `sched_rollback_*`). | CLK-2, RNG-1, TMR-1, eBPFOS feature | Instantiate the scheduler contract too; pin the eBPFOS release + patch; add two-boot/rollback acceptance tests to a nightly job. Done when all contracts are proved and the check runs. |
| **N-13** | **Closed.** `formal/ChaosMesh.lean` models `wb seed from-chaosmesh` as a total decision function (`compile_outcome`): every CR yields one well-formed canonical event (`compile_emit_wellformed`, `compile_emits_single`) or an explicit documented refusal (`refusal_reason_nonempty`); exact field maps (`time/net/io/pod_emit_mapping`) and refusals for IOChaos latency/attrOverride/mistake, bad errno/methods, percent 0/out-of-range, whitespace path, NetworkChaos partition/duplicate/corrupt/bandwidth and bad loss/latency, TimeChaos bad/zero offset, PodChaos unsupported action / missing `until`, unknown kind; dropped duration noted. `ChaosVectors.lean` refines the real FTLC-built `wb` on 141 generated CRs by `native_decide`; CI re-checks via `formal/gen_chaosmesh_vectors.py --check`. | K8s CRD/compiler, FLT-1..5 | Model the CRD compiler as a total function returning a seed or `Refused(reason)`; prove supported fields map exactly and unsupported fields refuse; add golden tests and a controller status contract test. Done when property tests and the spec cover all supported kinds. |
| **N-14** | **Closed (measured).** arm64 probe matrix 11/11 PASS (`PROBE_SUMMARY fails=0 hash=6953b630f28f126b`), arm64 speed 0.61× full / 0.66× light vs native (HVF, no /dev/kvm), eBPFOS not built on arm64 (x86_64 only), anchors: A4 100/100 `ccaf76fe843c8580`, TTL `162380f3d28e8884`, MT mode2 100/100 `e26f6da95af64123`/oh `37788dc3beda20f5`, full-trace parity 10/10 `69e27bee710b00d1`. | arm64 feature, speed | Extend `formal/diff/probe.c` to all time/RNG call surfaces and run it on the arm64 runner; measure arm64 speed vs host native; add the result to `docs/arm64-parity.md`. Done when the parity table has no blank rows for v1.0 features. |
| **N-15** | **Closed (Lean refinement + CBMC machine-checked locally, 22/22 VERIFICATION SUCCESSFUL).** `shared/eff_core.h` extracts the A4 effect decisions and `detsim_eff.c` branches through it; `formal/EffCore.lean` proves refinement to `VOp` (`eff_sleep_rel_eq_vop`, `eff_sleep_abs_eq_vop`, …); `eff_selftest.c` passes. BPF bytecode body outside the claim. | TMR-1, eBPFOS feature | Add virtual-time advance to the kernel fmod_ret sleep path and eBPFOS sleep component; prove/verify it with the clock model (N-4); add a TTL-expiry workload to both kernel lanes. Done when TTL tests pass under kernel and eBPFOS lanes. |

---

## 5. Definition of done for v1.0

v1.0 is done when **all** of the following hold simultaneously:

1. **Spec coverage** — every requirement in §2 has a row in §4.1, and every row is
   backed by L/T/W/D/E or points to a numbered N with a plan in §4.3. No behavior is
   claimed as proved in README/announcements when its row says N.
2. **Proof gate** — `make formal` is green: all Lean libraries build with zero
   `sorry`, the axiom audit lists only `propext`, `Quot.sound`, `Classical.choice`,
   oracle witnesses pass, `diff_seed_hash.py` agrees on every case (199/199 on the current corpus), and
   `semantic_diff.py` passes on both the real-kernel and virtual arms. Local gate:
   `bash formal/verify.sh` prints `verify: ALL OK` and
   `ptrace_state_diff: OK (800/800 generated cases)`; CBMC harnesses run with
   `WB_REQUIRE_CBMC=1 bash formal/cbmc/run.sh` and print `VERIFICATION SUCCESSFUL`.
3. **Userspace** — `./demo.sh` completes in a few seconds: `wb doctor` READY,
   same-seed `RESULT: MATCH`, fault injection, oracle PASS/forbid PASS, covloop
   refusal/measurement as specified; seed v1.1 with `proc.kill`/`pct`/`path`/
   `until` is implemented fail-closed; `wb install` is sparse and its CI template
   fails until a real repo target is supplied.
4. **Kernel & WB kernel** — the pinned kernel recipe builds x86_64 and arm64;
   A4 100/100 seed 1 `ccaf76fe843c8580`, seed 2 20/20 `7324d7c671fed1c5`,
   multi-thread 100/100 `e26f6da95af64123` with matching order hash; every ablation
   is nondeterministic; full stack speed ≤ 1.0× host native (measured 0.62× with
   `mitigations=off pti=off`); sleep-skip advances virtual time and TTL works.
5. **eBPFOS** — the component bundle publishes/rolls back in scope, two boots are
   byte-identical, out-of-scope stays real, and the 5-level patch / `no5lvl`
   workaround is in the release recipe.
6. **QEMU snapshot** — the patched-QEMU harness gets `H_record == H0 == H1 == H2`;
   the 4-node tree verifies 4/4 from a clean build with stable `tree.json` hash;
   leaf replay matches; the tree manager is reachable from `wb`.
7. **Kubernetes** — a `DeterministicRun` CR (including Chaos Mesh Time/Network/IO/
   PodChaos fields) creates a Job that reports `RESULT: MATCH plan=… trace-hash=…
   repeats=2`; applying the same CR twice yields the same trace hash; unsupported
   fields yield `RESULT: REFUSED` (exit 2) with a reason; the chart installs
   cleanly with namespaced RBAC only.
8. **arm64** — the parity table for v1.0 kernel features has no unexplained gaps;
   the CLI builds and runs its seed/oracle tooling; the local arm64 probe
   (`kernel/arm64/src/probe_arm64.c`, FTLC) prints `PROBE_SUMMARY fails=0 hash=6953b630f28f126b`;
   explicitly deferred lanes (QEMU TCG/icount, patched-QEMU snapshot, eBPFOS) are
   listed as deferred in README and `docs/arm64-parity.md`.
9. **Multi-node** — `wb multi` reproduces per-node hashes for N≥2, with the
   single-process and socket lockstep arms agreeing.
10. **Honest reporting** — `docs/spec.md` §4.3 is the authoritative gap list; the
    README's "What this cannot do" agrees with it; pilot findings (platform limit,
    `/tmp` state, multi-thread default) are either fixed or listed here; no
    "green but nothing verified" CI path remains.

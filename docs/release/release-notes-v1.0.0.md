# world-balance v1.0.0

Released 2027-01-01. `v1.0.0` is the first release covered by a normative
specification ([`docs/spec.md`](../spec.md): behaviour IDs, proof matrix, open-gap
register) and an item-by-item acceptance run ([`docs/acceptance-v1.0.md`](../acceptance-v1.0.md):
**10 PASS, 0 FAIL, 0 PARTIAL**).

---

## 中文

**给同一个种子，同一份 trace；出错的那一条，改一个事件就能重放。**

world-balance（别名 haschwalth）是面向 Linux 二进制的确定性测试工具：用户态 ptrace 回归、
故障注入 + 不变量 oracle、覆盖率引导的故障计划探索，加上内核级确定性时间/RNG/调度、
QEMU 快照与多宇宙回放、真实 Raft 集群 demo 和 Kubernetes operator。实现是 **FTLC 编出的
C++23 `wb` 单二进制**（CLI、种子解析、覆盖率循环、oracle 库）；只有贴内核 ABI 的层
（ptrace、raw BPF/struct_ops、BPF 字节码）保留 C 头文件，不出现 gcc/clang。

### 自 v0.1.0 以来的新增

- **detsim-seed v1.1**：新增 `proc.kill`（signal/count）、`proc.pause`（`until=` 窗口）、
  任意事件的 `until=` 窗口、`pct=`、`path=` glob；解析器 fail-closed（未知 token = 退出 2
  并报行号），语法表只有一份（`seed/seed_grammar.table`），C++ / C / Python / Lean 共用。
  `wb seed from-chaosmesh` 把 TimeChaos / NetworkChaos loss+delay / IOChaos fault /
  PodChaos pod-kill 编译成种子，表达不了的字段带原因拒绝，不近似。
- **内核故障引擎（x86_64 + arm64）**：A4 内核路径和 arm64 内核路径都实现了 FLT-1..6
  （`clock.jump`、`disk.errno`、`net.delay`、`net.loss`、`proc.kill`、`proc.pause`），
  决策来自经 CBMC 细化的 `shared/fault_core.h`；两架构的故障臂 hash 逐位相同。
- **真实 Raft 三节点确定性 / 崩溃 / 多宇宙**（`make raft-demo`）：未修改的
  `github.com/hashicorp/raft v1.7.2`、默认配置，三个 QEMU guest 共用一个虚拟时钟；
  无故障基线 4/4、第 8 条命令后 leader 确定性崩溃 4/4、在崩溃点 `savevm` 后
  `loadvm` 回滚的两条分支分别精确命中各自基线 4/4。
- **Kubernetes CRD + operator 端到端**：`DeterministicRun`（`wb.dev/v1alpha1`）由命名空间内
  operator 变成 Job；egress-a k3s 真实镜像运行 `.status` 为
  `match: true, planHash: e651df868b6fbd44, traceHash: 487f211334a69847`；同一入口点跑两次
  得到同一 `trace-hash=bdafe37e5204a66b`；不支持的 `IOChaos action: latency` 输出
  `RESULT: REFUSED`（退出 2）；chart 只渲染 ConfigMap + Job，`helm lint` 通过。
- **Lean 4 证明栈 + CBMC**：`make formal` 一条命令跑完 Lean 库（效应语义、`EffectHandle`、
  种子语法/规范化/FNV-1a、五个 oracle 不变量与自定义路径、时钟/定时器/RNG/调度契约、
  故障窗口/count/pct/glob 组合、锁步多节点、覆盖率与盲搜索可分离性、快照/IO 模型、
  eBPFOS 组件契约、跨架构 parity、Chaos Mesh 编译器全函数）、公理审计、见证与
  C↔Python↔Lean 差分；`formal/cbmc/` 的 **10 个细化 harness / 238 条断言**全部
  `VERIFICATION SUCCESSFUL`。本地 `make formal` 输出 `verify: ALL OK`。
- **证明栈抓到的 bug**：CBMC 的 `ptrace_state` 细化门发现 `ps_proc_pause_idx` 没有检查
  `e->fired`（`proc.pause` 可能重复触发），已在 `e3f5f59` 修复；同一次还修正了两个
  与窗口/count 语义不符的 fixture。arm64 parity 审计修掉了 `gettimeofday` / eBPF
  `getrandom` 在 `sys_exit` 处取错参数寄存器（应读 `orig_x0`）的 bug。Lean 模型自带
  反例见证，证明定理不是空的。
- **CLI 补齐**：`wb multi`（单进程 / socket 锁步，`--verify` 断言两者 hash 一致）、
  `wb tree`（QEMU 快照树 build/verify/replay）、`wb seed from-chaosmesh`、稀疏
  `wb install`（119 个文件，CI 模板占位符未替换前必然失败）、`wb oracle` 可扩展不变量与
  轻量断言、`wb run --sched` 确定性串行调度。
- **揭示的修复**（v0.1.0 后的 pilot 反馈）：默认 PID/TID 虚拟化、虚拟 `nanosleep` 推进、
  covloop `cov=0` 退出 3、串行调度下 tracee ordinal 重新 1 起始。

### 关键数字（实测）

| 项目 | 实测 |
|---|---|
| 验收表 | **10 PASS / 0 FAIL / 0 PARTIAL**（`docs/acceptance-v1.0.md`） |
| 快速开始 | `./demo.sh` 从干净 clone 通过，`demo: OK in 1s`（egress-a） |
| harness 自检 | 25 passed, 0 failed（含 v1.1 用例） |
| 证明 | Lean 零 `sorry`，公理仅 `propext`/`Quot.sound`/`Classical.choice`；`diff_seed_hash` 199/199；`ptrace_state_diff` 800/800 + 500/500 globs；CBMC 10/10 harness、238 断言 |
| 确定性（A4 / TTL / MT） | 100/100 `ccaf76fe843c8580` / `162380f3d28e8884` / `e26f6da95af64123`（oh `37788dc3beda20f5`），x86 与 arm64 相同 |
| 速度 | x86 KVM 完整栈 **0.62×** 主机原生（轻量 0.39×）；arm64 HVF **0.61× / 0.66×**；ptrace 46.5–52.4×；seccomp 23.4–26.9×；eBPFOS fastpath 17.36–17.67× |
| QEMU 快照 | `H_record == H0 == H1 == H2`；4 节点快照树 4/4 verify |
| Raft 三节点 | 无故障 4/4、leader 崩溃 4/4、多宇宙两条分支各 4/4（数字见 `docs/raft-demo.md`） |
| Kubernetes | operator e2e `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2` |
| 故障引擎 | x86 与 arm64 故障臂 hash 逐位相同 |

### 证明与只测量

**证明（Lean / CBMC）**：抽象效应模型（同种子确定性、暂停/恢复、回滚截断、fork 分支独立、
恰好一次计数）、`wb::EffectHandle` 线性 API 与 EFF-1..6 对应、种子语法/规范化/hash 核心、
五个 oracle 判定谓词、时钟/定时器/RNG/调度契约、故障选择（窗口/count/pct/glob）、锁步节点模型、
覆盖率分离、快照/IO 模型、eBPFOS 组件安装/回滚/作用域契约、跨架构可见语义 parity、
Chaos Mesh 编译器全函数；以及共享 C 核心的 CBMC 细化。

**只测量（重复运行 / 消融，不是定理）**：具体内核/eBPF/QEMU 实现本体（BPF 字节码体未细化）、
A4/TTL/MT 的 100/100 与消融、内核故障引擎、QEMU 快照与树、真实 Raft 三节点、K8s operator
端到端、全部速度数字与用户态 quickstart 数字。

### 局限（老实写）

详见 README 的 "What this cannot do" 与 `docs/spec.md` §4.3 的开放项（N-1 残余、N-4 独立
REALTIME/MONOTONIC 与 `timerfd`、N-5 QEMU 快照的形式连接、N-7 arm64 vDSO 实测差分、
N-8 逐事件操作语义、N-11 oracle 观测差分）。要点：没有通用 SMP 确定性；用户态没有真内存
快照（`snapbranch` 是确定性重放）；vDSO 时钟读需要内核补丁；A3 不拦 RDRAND/RDSEED；
traced path 覆盖是覆盖点级；网络故障只在 syscall 边界；内核故障引擎有明确边界（`path=`
glob 被拒、`proc.kill`/`proc.pause` 只针对 actor 0、≤32 个事件、负时钟跳变不支持等）；
arm64 只走内核路线（TCG/icount、补丁 QEMU 快照、eBPFOS 未移植）；内核/QEMU/K8s 部分需要
自己的机器；GitHub Actions 已由仓库所有者关闭，所有门禁都在本地运行。

### 快速开始

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh
```

其余用法与 v0.1.0 相同（`wb doctor`、`wb run`、`wb seed`、`wb oracle`、`wb covloop`、
`wb install`），另见 `README.md` 的 Proof matrix 与 Raft demo 两节。

---

## English

**Same seed, same trace. When it breaks, replay the one event that broke it.**

world-balance (alias haschwalth) is a determinism testing toolkit for Linux binaries:
userspace ptrace regression, fault injection with an invariant oracle, and coverage-guided
fault-plan exploration — plus kernel-level deterministic time/RNG/scheduling, QEMU snapshot
and multiverse replay, a real Raft cluster demo and a Kubernetes operator. It is one
**C++23 `wb` binary built by FTLC** (CLI, seed parser, coverage loop, oracle library); only
kernel-ABI layers (ptrace, raw BPF/struct_ops, BPF bytecode) stay C headers, and gcc/clang
are never used.

### New since v0.1.0

- **detsim-seed v1.1**: new `proc.kill` (signal/count), `proc.pause` (`until=` window),
  `until=` windows on any event, `pct=`, `path=` glob; fail-closed parser (unknown token =
  exit 2 with line number); one shared grammar table for C++ / C / Python / Lean.
  `wb seed from-chaosmesh` compiles TimeChaos / NetworkChaos loss+delay / IOChaos fault /
  PodChaos pod-kill into a seed and refuses what it cannot express, never approximating.
- **Kernel fault engine (x86_64 + arm64)**: both the A4 kernel lane and the arm64 kernel lane
  implement FLT-1..6 (`clock.jump`, `disk.errno`, `net.delay`, `net.loss`, `proc.kill`,
  `proc.pause`) driven by the CBMC-refined `shared/fault_core.h`; fault-arm hashes are
  identical on both architectures.
- **Real Raft 3-node determinism / crash / multiverse** (`make raft-demo`): unmodified
  `github.com/hashicorp/raft v1.7.2` with the default config in three QEMU guests on one
  shared virtual clock — no-fault baseline 4/4, deterministic leader crash after the eighth
  command 4/4, and `savevm`/`loadvm` multiverse branches reproducing the two baselines 4/4.
- **Kubernetes CRD + operator end to end**: a `DeterministicRun` (`wb.dev/v1alpha1`) is
  reconciled by a namespaced operator into a Job; on egress-a's k3s with the real image,
  `.status` reported `match: true, planHash: e651df868b6fbd44, traceHash: 487f211334a69847`;
  the entrypoint run twice produced the same `trace-hash=bdafe37e5204a66b`; unsupported
  `IOChaos action: latency` returned `RESULT: REFUSED` (exit 2); the chart renders only a
  ConfigMap + Job and `helm lint` is clean.
- **Lean 4 proof stack + CBMC**: `make formal` builds the Lean libraries (effect semantics,
  `EffectHandle`, seed grammar/canonicalisation/FNV-1a, the five oracle invariants and custom
  paths, clock/timer/RNG/scheduler contracts, fault window/count/pct/glob composition,
  lockstep nodes, coverage-vs-blind separation, snapshot/IO, eBPFOS component contracts,
  cross-arch parity, total Chaos Mesh compiler), runs the axiom audit, witnesses and
  C↔Python↔Lean differentials; `formal/cbmc/` runs **10 refinement harnesses / 238
  assertions**, all `VERIFICATION SUCCESSFUL`. Local `make formal` prints `verify: ALL OK`.
- **Proof-caught bugs**: the CBMC `ptrace_state` refinement gate caught
  `ps_proc_pause_idx` ignoring `e->fired` (`proc.pause` could fire more than once), fixed in
  `e3f5f59`, together with two fixtures that mis-encoded window/count semantics. The arm64
  parity audit fixed `gettimeofday` and the eBPF `getrandom` hook reading the wrong argument
  register at `sys_exit` (must use `orig_x0`). The Lean model carries explicit bug witnesses
  so the theorems are not vacuous.
- **CLI additions**: `wb multi` (single-process / socket lockstep, `--verify` asserts both
  agree), `wb tree` (QEMU snapshot tree build/verify/replay), `wb seed from-chaosmesh`,
  sparse `wb install` (119 files; its CI template guard fails until a real target replaces
  the placeholders), extensible oracle invariants and lightweight assertions, deterministic
  `wb run --sched`.
- **Pilot fixes after v0.1.0**: default PID/TID virtualisation, virtual `nanosleep` advance,
  covloop `cov=0` exit 3, tracee ordinals reset to 1-based in the serial scheduler.

### Numbers (measured)

| item | measured |
|---|---|
| acceptance table | **10 PASS / 0 FAIL / 0 PARTIAL** (`docs/acceptance-v1.0.md`) |
| quickstart | `./demo.sh` from a clean clone, `demo: OK in 1s` (egress-a) |
| harness self-check | 25 passed, 0 failed (includes v1.1 cases) |
| proofs | Lean zero `sorry`, axioms only `propext`/`Quot.sound`/`Classical.choice`; `diff_seed_hash` 199/199; `ptrace_state_diff` 800/800 + 500/500 globs; CBMC 10/10 harnesses, 238 assertions |
| determinism (A4 / TTL / MT) | 100/100 `ccaf76fe843c8580` / `162380f3d28e8884` / `e26f6da95af64123` (oh `37788dc3beda20f5`), identical on x86 and arm64 |
| speed | x86 KVM full stack **0.62×** host native (light 0.39×); arm64 HVF **0.61× / 0.66×**; ptrace 46.5–52.4×; seccomp 23.4–26.9×; eBPFOS fastpath 17.36–17.67× |
| QEMU snapshot | `H_record == H0 == H1 == H2`; 4-node snapshot tree 4/4 verify |
| Raft 3-node | no-fault 4/4, leader crash 4/4, both multiverse branches 4/4 (`docs/raft-demo.md`) |
| Kubernetes | operator e2e `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2` |
| fault engine | x86 and arm64 fault-arm hashes identical |

### Proved vs measured only

**Proved (Lean / CBMC)**: the abstract effect model (same-seed determinism, suspend/resume,
rollback truncation, fork independence, exactly-once accounting), the `wb::EffectHandle`
linear API against EFF-1..6, the seed grammar/canonicalisation/hash core, the five oracle
decision predicates, clock/timer/RNG/scheduler contracts, fault selection
(windows/count/pct/glob), the lockstep node model, coverage separation from blind, the
snapshot/IO model, eBPFOS install/rollback/scope contracts, cross-arch visible parity, the
total Chaos Mesh compiler; and code-level CBMC refinement of the shared C cores.

**Measured only (repeated runs / ablations, not theorems)**: the concrete kernel, eBPF and
QEMU implementations (BPF bytecode bodies are not refined), the A4/TTL/MT 100/100 results
and ablations, the kernel fault engine, QEMU snapshot and tree, the real Raft 3-node runs,
the Kubernetes operator e2e, and every speed number and userspace quickstart number.

### Limits (honest)

See README "What this cannot do" and the open items in `docs/spec.md` §4.3 (N-1 residual,
N-4 independent REALTIME/MONOTONIC and `timerfd`, N-5 formal QEMU snapshot link, N-7 live
arm64 vDSO differential, N-8 per-event operational semantics, N-11 oracle observation
differential). In short: no general SMP determinism; no userspace memory snapshot
(`snapbranch` is deterministic replay); vDSO clock reads need a kernel patch; A3 does not
intercept RDRAND/RDSEED; traced-path coverage is site-level; network faults are
syscall-boundary only; the kernel fault engine has explicit boundaries (`path=` glob refused,
`proc.kill`/`proc.pause` actor 0 only, ≤32 events, no negative clock jump, ...); arm64 is the
kernel route only (no TCG/icount, patched-QEMU snapshot, or eBPFOS); kernel/QEMU/K8s parts
need their own machines; GitHub Actions is disabled by the repository owner and every gate is
a local command.

### Quick start

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh
```

The rest of the workflow is unchanged from v0.1.0 (`wb doctor`, `wb run`, `wb seed`,
`wb oracle`, `wb covloop`, `wb install`); see README's proof matrix and Raft demo sections.

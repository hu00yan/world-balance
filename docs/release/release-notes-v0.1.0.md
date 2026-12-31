# world-balance v0.1.0

## 中文

**给同一个种子，同一份 trace；出错的那一条，改一个事件就能重放。**

world-balance（别名 haschwalth）是 detsim 这轮实验的产品化：面向 Linux 二进制的确定性测试工具。
一条 CLI 串起确定性回归 → 故障注入 + 不变量 oracle → 覆盖率引导的故障计划探索；实现是
**C++23、FTLC 编译出的单个 `wb` 二进制**（CLI、种子解析、oracle 库、coverage loop、scan 都在里面），
只有贴内核 ABI 的层（ptrace、raw BPF/struct_ops、BPF 字节码）保留 C 头文件。

### 本版内容

- **确定性回归**：`wb run --seed 7 -- ./bin args` 同种子跑两次逐条系统调用比对；`wb diff` 报第一处分叉。
- **detsim-seed v1**：文本事件表（时钟跳变、磁盘 errno、网络丢包/延迟、调度选择），规范形 + FNV-1a 哈希
  + diff + 按事件变异；C / C++ / Python 参考实现的哈希逐位一致（`f5ec4006991fe821` 等）。
- **故障注入 + 不变量 oracle**：`oracle/src/inv.hpp` 5 个不变量（atomicity / durability /
  recovery_consistency / monotonicity / idempotence），4 个回调接入；`wb oracle --expect` /
  `--forbid` 进 CI；`wb scan` 做随机故障计划统计。
- **覆盖率引导循环** `wb covloop`：covbh 38 覆盖点 vs blind 33，distinct behaviors ~6.5×，
  每个 rep 都保存可重放的违约种子。
- **harness**：`tracesample` / `tracediff` / `snapbranch` / `fasttrace`（seccomp user-notif，
  比 ptrace 快 2.2×）/ `speedbench`，自检 15/15 PASS。
- **QEMU**：确定性 TCG 配置（5/5 逐字节一致）；打两个补丁的 QEMU 8.2.2 支持 record 中途
  `savevm`/`loadvm` 时间旅行（`H_record == H0 == H1 == H2`，单 vCPU，loadvm 在 QMP stop 后发）；
  设备确定性表 + `shift=off`/`sleep=off` 输入丢弃陷阱；KVM 模板 `qemu/kvm-deterministic-guest.sh`。
- **内核层**（手动构建）：vDSO/timekeeping 补丁、A3 内核 RNG（比 CRNG 更快）、E2 FTLC-only
  sched_ext struct_ops loader、A4 整机集成、eBPF 能力探针。
- **KVM 近原生确定性**：补丁 6.12.99 访客内核 + `mitigations=off pti=off`，完整确定性栈
  **0.62× 主机原生**（轻量栈 0.39×），对比 ptrace 46.5–52.4× / seccomp 23.4–26.9×。
  原最贵的 `fmod_ret ktime_get_real_seconds`（+0.70 µs/op）换成 syscall 边界 `__x64_sys_time`
  钩子。分层边界表见 `speed/LAYERS.md`。
- **形式化**：Lean 4 零 `sorry` 证明：效应语义（同种子确定性、暂停/恢复可组合、回滚不泄漏、
  fork 分支互不污染，带两个反例）+ **detsim-seed v1 解析/规范化/FNV-1a 哈希**（C=Python，
  200/200 语料一致）+ **5 个 oracle 不变量**（checker ↔ 不变量，每个突变类有触发见证）；
  `make formal` 一键跑（`lake build` + 公理审计 + 见证 + 差分），`.github/workflows/formal.yml` 为 CI 门。
- **Agent 工具链**：`skills/world-balance/SKILL.md`、`ci/world-balance.yml`（GitHub Actions：
  FTLC 下载 → 构建 → 回归 → oracle → covloop）、`wb install --into REPO --with-skill --with-ci`。

### 关键数字

| 项目 | 实测 |
|---|---|
| harness 自检 | 15/15 PASS |
| 速度 | KVM 完整栈 0.62× / 轻量栈 0.39× 主机原生；ptrace 46.5–52.4×；seccomp 23.4–26.9× |
| oracle 检出 | m0 原子性 40/150；m1 durability 129/150；m2 recovery 108/150；m3 monotonicity 23/150；m4 idempotence 108/150；clean logq 0/100 |
| covloop | covbh 38 ids vs blind 33；~6.5× behaviors；oracle 5/5 rep |
| QEMU | 5/5 逐字节一致；icount 1.0–1.1× 纯 TCG；快照 record == 3 分支 |
| 内核 | A3 RNG syscall −24%、get_random_bytes −90%；eBPF clock 钩子 +46–55%/调用（stock 6.8）；整机 100/100 一致 |

### 局限（老实写）

没有 SMP 确定性（QEMU rr 拒 smp>1，ptrace 串行调度协作式）；用户态无真内存快照（`snapbranch`
是重放；VM 级快照要打补丁的单 vCPU QEMU 8.2.2）；vDSO 时钟读需内核补丁；A3 不拦 RDRAND/RDSEED
（需 `nokaslr random.trust_cpu=off`）；traced path 覆盖是覆盖点级（38 个 `COV(id)`）；
网络故障只在 syscall 边界；CI 只跑用户态；内核/QEMU/KVM 部分为手动配方。

### 快速开始

```sh
make                                               # FTLC 构建 C++23 wb + harness + oracle + covloop
./wb doctor --build
./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile .wb/fault.seed --expect atomicity
./wb covloop --iters 300 --reps 1 --arms covbh,blind
./wb install --into /path/to/your/repo --with-skill --with-ci
```

---

## English

**Same seed, same trace. When it breaks, replay the one event that broke it.**

world-balance (alias: haschwalth) is the productized detsim toolkit for deterministic testing
of Linux binaries: deterministic regression, fault injection with an invariant oracle, and
coverage-guided fault-plan exploration in one CLI. It is a **single C++23 binary built by
FTLC** (CLI, seed parser, oracle library, coverage loop, scan); only kernel-ABI layers
(ptrace, raw BPF/struct_ops, BPF bytecode) stay C-style headers.

### In this release

- **Deterministic regression**: `wb run --seed 7 -- ./bin args` traces twice and diffs;
  `wb diff` reports the first divergence.
- **detsim-seed v1**: text event list (clock jump, disk errno, net loss/delay, scheduler
  picks) with canonical form, FNV-1a hash, diff and event-level mutation; C / C++ / Python
  reference hashes agree (`f5ec4006991fe821` etc.).
- **Fault injection + invariant oracle**: `oracle/src/inv.hpp` five invariants
  (atomicity, durability, recovery_consistency, monotonicity, idempotence), four callbacks;
  `wb oracle --expect/--forbid` for CI; `wb scan` for random fault-plan tallies.
- **Coverage loop** `wb covloop`: covbh 38 coverage ids vs blind 33, ~6.5× distinct
  behaviors, violating seeds saved as replayable files.
- **Harness**: `tracesample`, `tracediff`, `snapbranch`, `fasttrace` (seccomp user-notif,
  2.2× faster than ptrace), `speedbench`; self-check 15/15 PASS.
- **QEMU**: deterministic TCG config (5/5 byte-identical); patched QEMU 8.2.2 supports
  mid-run `savevm`/`loadvm` time travel (`H_record == H0 == H1 == H2`, single vCPU,
  `loadvm` after QMP `stop`); device determinism table + the `sleep=off`+`rr=record`
  input-drop trap; KVM template `qemu/kvm-deterministic-guest.sh`.
- **Kernel layer** (manual): vDSO/timekeeping patch, A3 kernel RNG (faster than CRNG),
  E2 FTLC-only sched_ext struct_ops loader, A4 whole-guest integration, eBPF probes.
- **Near-native KVM determinism**: patched 6.12.99 guest kernel + `mitigations=off pti=off`
  → full deterministic stack **0.62× host native** (light stack 0.39×) vs ptrace
  46.5–52.4× and seccomp 23.4–26.9×. The expensive `fmod_ret ktime_get_real_seconds`
  (+0.70 µs/op) is replaced by a syscall-boundary `__x64_sys_time` hook. Layer boundary in
  `speed/LAYERS.md`.
- **Formal model**: Lean 4, zero `sorry`: effect semantics (same-seed determinism,
  suspend/resume, rollback without leaks, fork-branch independence, two bug witnesses) +
  **detsim-seed v1 parser/hash proofs** (C = Python, 200/200 corpus) + **five oracle
  invariants** (checker ↔ invariant, a firing witness per mutant) — `make formal`
  (`lake build` + axiom audit + witnesses + differential), CI gate `.github/workflows/formal.yml`.
- **Agent toolchain**: `skills/world-balance/SKILL.md`, `ci/world-balance.yml` (FTLC
  download → build → regression → oracle → covloop), `wb install --into REPO
  --with-skill --with-ci`.

### Numbers

| item | measured |
|---|---|
| harness self-check | 15/15 PASS |
| speed | KVM full stack 0.62× / light 0.39× host native; ptrace 46.5–52.4×; seccomp 23.4–26.9× |
| oracle detection | m0 atomicity 40/150; m1 durability 129/150; m2 recovery 108/150; m3 monotonicity 23/150; m4 idempotence 108/150; clean logq 0/100 |
| covloop | covbh 38 ids vs blind 33; ~6.5× behaviors; oracle hit 5/5 reps |
| QEMU | 5/5 byte-identical; icount 1.0–1.1× plain TCG; snapshot record == 3 branches |
| kernel | A3 RNG −24% syscall / −90% `get_random_bytes`; eBPF clock hook +46–55%/call (stock 6.8); whole-guest 100/100 identical |

### Limits

No SMP determinism (QEMU rr refuses `smp>1`; ptrace serial scheduler is cooperative); no
userspace memory snapshot (`snapbranch` is replay; VM snapshots need patched single-vCPU
QEMU 8.2.2); vDSO clock reads need a kernel patch; A3 does not intercept RDRAND/RDSEED
(boot `nokaslr random.trust_cpu=off`); traced-path coverage is site-level (38 `COV(id)`);
network faults are syscall-boundary only; CI is userspace-only; kernel/QEMU/KVM parts are
manual recipes.

### Quick start

```sh
make
./wb doctor --build
./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile .wb/fault.seed --expect atomicity
./wb covloop --iters 300 --reps 1 --arms covbh,blind
./wb install --into /path/to/your/repo --with-skill --with-ci
```

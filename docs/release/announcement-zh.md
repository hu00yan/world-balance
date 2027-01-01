# world-balance v1.0.0（别名 haschwalth）

**给同一个种子，同一份 trace；出错的那一条，改一个事件就能重放。**

world-balance 是一套面向 Linux 二进制的确定性测试工具：确定性回归、故障注入 + 不变量
oracle、覆盖率引导的故障计划探索，以及内核级的确定性时间/RNG/调度栈。v1.0.0 是第一个
带有规范（[`docs/spec.md`](../spec.md)：行为 ID、证明矩阵、未证明项登记）和逐项验收
（[`docs/acceptance-v1.0.md`](../acceptance-v1.0.md)：**10 PASS / 0 FAIL / 0 PARTIAL**）的
版本。CLI、种子解析、覆盖率循环和 oracle 库是 **FTLC 编出的 C++23 单二进制**；只有贴内核
ABI 的层（ptrace、raw BPF/struct_ops、BPF 字节码）保留 C 头文件，不使用 gcc/clang。

## 能做什么

- **确定性回归**：`wb run --seed 7 -- ./your-binary args` 在带种子的 ptrace 追踪器下跑两次，
  逐条系统调用比对（`MATCH`，否则 `tracediff` 报第一处分叉）。PID/TID 记录为 tracee 序号；
  `nanosleep`/`clock_nanosleep` 推进虚拟时钟；多线程目标用 `wb run --sched`。
- **统一的 detsim-seed v1.1**：fail-closed 的文本事件表（`clock.jump`、带 `pct=`/`path=` 的
  `disk.errno`、`net.loss`、`net.delay`、`proc.kill`、`proc.pause`、`until=` 窗口、
  `sched.pick`），规范形、FNV-1a 哈希、diff 和按事件变异。C / C++ / Python / Lean 的规范化
  哈希一致（199/199 语料），解析器共用一份语法表。
- **故障注入 + 不变量 oracle 库**：5 个可复用状态不变量（atomicity / durability /
  recovery_consistency / monotonicity / idempotence）+ 最多 16 个自定义不变量与轻量断言
  `--expect-exit/--expect-output`。5 类注入 bug 各自被对应不变量命中；干净工作负载在 100 个
  随机故障计划里 0 误报。
- **覆盖率引导的故障计划循环**：`wb covloop` 变异种子事件，保留新增覆盖点或行为哈希的新颖性
  （`covbh`）；目标不打印 `COV` 时退出 3。
- **内核故障引擎（x86_64 与 arm64）**：自建的确定性 guest 内核（Linux 6.12.99）里实现
  FLT-1..6，与 ptrace 语义一致；两架构的故障臂 hash 逐位相同。
- **真实 Raft 确定性、崩溃与多宇宙**：`make raft-demo` 在三个 QEMU guest 上跑未修改的
  `github.com/hashicorp/raft v1.7.2`（默认配置），共用一个虚拟时钟：无故障基线 4/4、
  第 8 条命令后 leader 确定性崩溃 4/4、`savevm`/`loadvm` 回滚分支各自命中基线 4/4。
- **QEMU 快照与时间旅行**：两个 QEMU 8.2.2 补丁让 record 中途 `savevm`、再 `loadvm` 分支
  （`H_record == H0 == H1 == H2`）；4 节点快照树（`wb tree`）可复现地 build/verify/replay。
- **Kubernetes**：`wb seed from-chaosmesh` 把 Chaos Mesh 实验编译成种子；`DeterministicRun`
  CRD + 命名空间 operator 把 CR 变成 Job，输出 `RESULT: MATCH plan=… trace-hash=… repeats=2`。
  在真实 k3s 上用 `wb-runner` 镜像端到端验证：`.status` 为 `match: true,
  planHash: e651df868b6fbd44, traceHash: 487f211334a69847`；不支持的字段带原因拒绝（退出 2）。
- **证明栈**：Lean 4（零 `sorry`，公理只有 `propext`、`Quot.sound`、`Classical.choice`）
  证明抽象效应模型（同种子确定性、暂停/恢复、回滚、分支独立、线性 effect 计数）、
  `EffectHandle` API、种子语法/哈希、oracle 不变量、时钟/RNG/调度契约、故障选择、锁步节点、
  覆盖率分离、快照、eBPFOS 契约、跨架构 parity 和 Chaos Mesh 编译器全函数。
  `formal/cbmc/` 细化 10 个共享 C 核心（238 条断言全部 `VERIFICATION SUCCESSFUL`）。
  CBMC 门抓到过一个真实 bug（`proc.pause` 未检查 fired 标志，已在 `e3f5f59` 修复）。

## 关键数字（实测）

| 项目 | 实测 |
|---|---|
| 验收 | 10 PASS / 0 FAIL / 0 PARTIAL（`docs/acceptance-v1.0.md`） |
| 快速开始 | 干净 clone 上 `./demo.sh`：`demo: OK in 1s` |
| harness 自检 | 25 passed, 0 failed |
| 确定性 | A4 100/100 `ccaf76fe843c8580`；TTL 100/100 `162380f3d28e8884`；MT 100/100 `e26f6da95af64123`（顺序 hash `37788dc3beda20f5`）——x86 与 arm64 相同 |
| 速度 | x86 KVM 完整栈 **0.62×** 主机原生（轻量 0.39×）；arm64 HVF **0.61× / 0.66×**；ptrace 46.5–52.4×；seccomp 23.4–26.9×；eBPFOS HTTP fastpath 17.36–17.67× |
| QEMU | 快照 record == 3 分支；4 节点树 4/4 verify |
| Raft 三节点 | 基线 4/4、崩溃 4/4、多宇宙两条分支 4/4 |
| Kubernetes | 真实 operator e2e `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2` |

## 没有声称什么

- **不是定理的部分**：具体的内核、eBPF、QEMU 实现。BPF 字节码体未细化，Lean 契约约束的是
  它们调用的决策函数。A4/TTL/MT 100/100、消融、QEMU 快照、Raft demo、Kubernetes e2e 和
  所有速度数字都只是实测。
- **没有通用 SMP 确定性**：QEMU record/replay 拒绝 `smp>1`；ptrace 串行调度器是协作式的
  （只对值检查的 futex 等待精确，其它阻塞靠 50 ms 看门狗）。单队列 FIFO 调度器不是通用 SMP
  调度器。
- **用户态没有真内存快照**：`snapbranch` 是确定性重放到第 N 个事件，不是 COW/CRIU 镜像；
  VM 快照需要打过补丁的单 vCPU QEMU 8.2.2。
- **vDSO 时钟读需要内核补丁**；eBPF 够不到 vDSO。A3 不拦 RDRAND/RDSEED（需
  `nokaslr random.trust_cpu=off`）。
- **traced path 覆盖是覆盖点级**（显式 `COV(id)`），不是基本块级。
- **网络故障只在 syscall 边界**（丢包/延迟），不是包级 TCP 模型。
- **内核故障引擎有边界**：`path=` glob 被拒、`proc.kill`/`proc.pause` 只针对 actor 0、
  ≤32 个事件、不支持负时钟跳变；内核部分是需要自己构建启动的配方，不是一键安装。
- **arm64 只走内核路线**：QEMU TCG/icount、补丁 QEMU 快照、eBPFOS 组件层未移植。
- **未证明义务**登记在 `docs/spec.md` §4.3（N-1 残余、N-4、N-5、N-7、N-8、N-11），与
  README 的 "What this cannot do" 一致。
- **CI 已关**：GitHub Actions 由仓库所有者关闭；门禁都是本地命令（`make formal`、
  `WB_REQUIRE_CBMC=1 bash formal/cbmc/run.sh`、`./demo.sh`、`harness/tests/sanity.sh`、
  `make raft-demo`），不用 CI 状态作为证据。

## 怎么用

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh                                    # 构建 + doctor + MATCH + oracle + covloop

./wb install --into /path/to/your/repo --with-skill --with-ci
cd /path/to/your/repo && ./tools/world-balance/wb doctor --build
./tools/world-balance/wb run --seed 7 -- ./your-binary args
./tools/world-balance/wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./tools/world-balance/wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed \
    --seedfile .wb/fault.seed --expect atomicity
./tools/world-balance/wb covloop --iters 300 --reps 1 --arms covbh,blind
make raft-demo                              # 三节点真实 Raft，崩溃 + 多宇宙
```

面向 agent 的步骤、前置条件、失败排查和退出码约定在 `skills/world-balance/SKILL.md`；
规范与验收记录在 `docs/spec.md` 和 `docs/acceptance-v1.0.md`；自 v0.1.0 以来的全部变化在
`docs/release/release-notes-v1.0.0.md`。
仓库：https://github.com/hu00yan/world-balance（当前私有）。

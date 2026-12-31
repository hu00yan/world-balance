# world-balance（别名 haschwalth）——发布草稿（中文）

**给同一个种子，同一份 trace；出错的那一条，改一个事件就能重放。**

world-balance 是 detsim 这一轮实验的产品化：一套面向 Linux 二进制的确定性测试工具。
它把「确定性回归 → 故障注入 + 不变量 oracle → 覆盖率引导的故障计划探索」串成一条命令行，
每个环节都带着当时实测的数字。实现是 **C++23、FTLC 编出的单个 `wb` 二进制**（CLI、种子解析、
覆盖率循环、oracle 库都在里面）；只有必须贴内核 ABI 的层（ptrace、raw BPF/struct_ops、
BPF 字节码）保留 C 风格头文件。

## 能做什么

- **确定性回归**：`wb run --seed 7 -- ./your-binary args` —— 同一个种子跑两次，
  逐条系统调用比对 trace；一致输出 `MATCH`，不一致直接报出第一处分叉
  （`tracediff` 告诉我们 `event i: getrandom / openat / ...`）。
  CLI 会为每次重复换一个干净工作目录，目标程序只要用相对路径就天然从零状态开始。
- **统一的种子格式 detsim-seed v1**：一个文本事件表（时钟跳变、磁盘 errno、网络丢包/延迟、
  调度选择），有规范形、FNV-1a 哈希、diff 和按事件语义的变异；trace 头里写着产生它的
  plan 哈希。C 与 Python 解析器的哈希一致（`f5ec4006991fe821` 这类值逐位对得上）。
- **故障注入 + 不变量 oracle 库**：`oracle/src/inv.hpp` 给出 5 个可复用不变量
  （atomicity / durability / recovery_consistency / monotonicity / idempotence），
  工作负载填 4 个回调即可接入，输出 `INVARIANT <kind>` 与一行 `INVSTAT`。
  对 5 个突变体逐一命中各自的 bug 类，干净工作负载在 100 个随机故障计划里 0 误报。
- **覆盖率引导的故障计划循环**：`wb covloop` 按事件变异种子，用覆盖点 + 行为哈希
  （covbh）当反馈。实测 38 个覆盖点 vs 盲变异 33 个，distinct behaviors 约 6.5 倍；
  每个 rep 都找到了违反不变量的种子，并把它保存成可重放的 `.seed` 文件。
- **快照与时间旅行（单 vCPU）**：给 QEMU 8.2.2 打两个补丁
  （`replay_can_snapshot()` 在 PLAY 模式放行；`kvmvapic` 在 replay 下跳过 TAPR），
  record 中途 `savevm`，再两次 `loadvm`，实测 `H_record == H0 == H1 == H2`。
- **QEMU 设备确定性**：定时器（TSC/HPET/acpi_pm）在有 icount 时 2/2 一致；块设备要
  `blkreplay`，网络要 `filter-replay`，串口/键盘在 rr 下自动记录。**坑**：
  `-icount shift=10,sleep=off` + `rr=record` 会静默丢掉全部外部异步输入
  （网络 0/3、串口 0 字节、键盘 0 事件），有输入设备时要用 `shift=auto` 或 `sleep=on`。
- **KVM 近原生确定性**：打过补丁的 6.12.99 访客内核（vDSO→syscall、种子 RNG、raw-tp 时钟、
  syscall 边界的 `time()` 钩子、nanosleep 跳过、sched_ext FIFO）+ `mitigations=off pti=off`，
  完整确定性栈 **0.62× 主机原生**（轻量版 0.39×），对比 ptrace 46.5–52.4× / seccomp 23.4–26.9×。
  原来最贵的 `fmod_ret ktime_get_real_seconds`（+0.70 µs/op）已换成 syscall 边界的
  `__x64_sys_time` 钩子。分层边界（我们接管时间/随机/调度/中断定时/外部 IO 顺序；其余
  syscall/文件系统/网络/进程生命周期全部转发真内核；内存序/原子性靠硬件 + 单 vCPU 串行）
  见 `speed/LAYERS.md`；启动模板 `qemu/kvm-deterministic-guest.sh`。
- **内核层**（手动构建）：vDSO/timekeeping 补丁让 glibc 的 `busybox date` 在所有
  clocksource 下读到虚拟时钟，两次独立启动逐字节一致；eBPF raw tracepoint 在
  stock Ubuntu 6.8 上改写 `clock_gettime`/`getrandom` 返回值（每次调用 +46–55%）；
  A3 内核 RNG 让 `getrandom`/`/dev/urandom`/`get_random_*` 由种子决定，而且比 CRNG
  **更快**（系统调用 −24%，内核 `get_random_bytes` −90%）；E2 用纯 FTLC + 手写 BPF
  字节码装上了 sched_ext struct_ops FIFO 调度器（不用 clang/libbpf）。
- **形式化**：Lean 4 模型（零 `sorry`，只用 `propext`/`Quot.sound`）证明了
  同种子确定性、暂停/恢复可组合、回滚不泄漏、fork 分支互不污染，并配了两个反例
  证明定理不是空的。

## 关键数字

| 项目 | 实测 |
|---|---|
| harness 自检 | 15/15 PASS |
| ptrace 开销 | ~68×（约 42 µs/事件）；seccomp user-notif 比 ptrace 快 2.2×（仍 32× 慢于原生） |
| oracle 检出 | m0 原子性 40/150 计划；m1 durability 129/150；m2 recovery 108/150；m3 monotonicity 23/150；m4 idempotence 108/150；clean logq 0/100 |
| covloop | covbh 38 ids vs blind 33；behaviors ~6.5×；oracle 命中率 5/5 rep |
| QEMU | 5/5 逐字节一致；icount 只比纯 TCG 慢 1.0–1.1×；shift=10 才是 ~20× 慢的来源 |
| 速度 | KVM + 补丁内核完整栈 0.62× 主机原生（轻量栈 0.39×）；ptrace 46.5–52.4×；seccomp 23.4–26.9× |
| 快照 | patched QEMU 8.2.2：record == 3 次分支 |

## 现在做不到的（老实说）

- **没有 SMP 确定性**：QEMU record/replay 拒绝 `smp>1`；ptrace 串行调度器是协作式的
  （只有值检查的 futex 精确，其它阻塞靠 50 ms 看门狗）。
- **用户态没有真内存快照**：`snapbranch` 是确定性重放到第 N 个事件，不是 COW 快照；
  也没有快照树/多宇宙管理界面。VM 级快照存在，但要打补丁的单 vCPU QEMU 8.2.2。
- **vDSO 时钟读需要内核补丁**；ebpf 够不到 vDSO，stock 内核只能改 syscall 路径。
- **A3 不拦 RDRAND/RDSEED**，需要 `nokaslr random.trust_cpu=off`。
- **traced path 的覆盖是覆盖点级**（38 个显式 `COV(id)`），不是基本块级；KCOV 在
  box 内核里没开，DynamoRIO 看不见 ptrace 子进程。
- **网络是 syscall 边界的丢包/延迟**，不是包级 TCP 模型。
- **CI 只能跑用户态**：内核补丁、sched_ext、QEMU/KVM、DynamoRIO 都要自己的机器。

## 怎么用

```sh
# 装进自己的 repo（同时用 FTLC 构建，顺带安装 skill 和 CI 模板）
./wb install --into /path/to/your/repo --with-skill --with-ci

# 第一次：体检（wb 在 install 时已构建好）
cd /path/to/your/repo && ./tools/world-balance/wb doctor --build

# 确定性回归：同种子跑两次，比 trace
./tools/world-balance/wb run --seed 7 -- ./your-binary args

# 故障注入 + 不变量 oracle
./tools/world-balance/wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./tools/world-balance/wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed \
    --seedfile .wb/fault.seed --expect atomicity

# 覆盖率循环
./tools/world-balance/wb covloop --iters 300 --reps 1 --arms covbh,blind
```

面向 agent 的完整步骤、前置条件、失败排查和 exit code 约定在
`skills/world-balance/SKILL.md`；CI 模板在 `ci/world-balance.yml`；
从零跑通的记录在 `docs/verification.md`。
仓库：https://github.com/hu00yan/world-balance（当前私有）。

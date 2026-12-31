# detsim SPEED — 接管层边界：必须接管 / 转发真内核 / 永远硬件

日期 2026-12-31 · jam_01MB64GKFVV1B2TMWSE2NGFHSX
测量环境：egress-a (6.18.0-boxd6, 8 vCPU) + A4 的 6.12.99 游客内核（bzImage.rng，KVM, 1 vCPU）。
同一 workload：~/detsim-harness/bin/target bench <file> 500000（6 syscalls/op：pwrite, pread,
clock_gettime, getrandom, sendto, recvfrom）。

## 分层表

| # | 层（外部 effect） | 有没有确定性风险 | 归属 | 机制与实测代价 |
|---|---|---|---|---|
| L1 | 时间：CLOCK_* / gettimeofday / time() / RDTSC / vDSO-vvar | 高（每次读都不同） | **必须接管（guest 内核）** | 虚拟时钟在 guest 内核里：vvar/vDSO 写虚拟时间，或 vDSO 强制走 syscall + syscall 边界改写。实测 clock_gettime syscall 改写（rawtp）= +0.28 µs/op（+4.7%，mask1 vs plain+rng）；vDSO 若不改（bzImage.novdso）则 glibc 读到真实时间，10/10 不同 |
| L2 | 随机：getrandom / /dev/urandom / CRNG / ASLR / canary | 高 | **必须接管（guest 内核）** | A3 补丁：getrandom/get_random_bytes 走 per-task seed PRNG。实测比原生 CRNG **更快**：plain 0.61 s → plain+rng 0.525 s（500k ops） |
| L3 | 调度 / 唤醒顺序 / 抢占 / 时间片 | 高（多线程 interleave） | **必须接管（guest 内核，>=6.12 sched_ext）** | sched_ext FIFO struct_ops（SCX_SLICE_INF，单 DSQ）+ 单 vCPU。实测 +~2%（0.61 → 0.62 s） |
| L4 | 中断 / 定时器：hrtimer、APIC/HPET、tick、nanosleep | 高（超时时刻） | **必须接管（guest 内核）** | 虚拟时钟驱动 hrtimer；nanosleep 由 fmod_ret 直接返回。**别挂 ktime_get_real_seconds**：pwrite 会调它，实测 +0.70 µs/op（mask13 1.02 s vs mask1 0.665 s） |
| L5 | IO 完成顺序 / 外部输入（磁盘、网卡、外部 RNG） | 高（如走真设备） | **hypervisor 接管** | guest 无真设备：rootfs 在 RAM (initramfs)，网络只 loopback；要真 virtio-blk/net 就 blkreplay/filter-replay 或只走 RAM |
| L6 | syscall 语义：open/read/write/pwrite/pread/mmap/brk/futex/epoll/signal/socket… | 无（确定性、无外部时间） | **转发给真 Linux 内核（guest 内核原样处理）** | 不挂 ptrace、不挂 seccomp、不挂 hook：guest 内核自己处理，hypervisor 只在 effect 边界介入。唯一代价是 KVM exit tax（见结果） |
| L7 | 文件系统 / 页缓存 / MM | 无 | **转发（guest 内核原样）** | 同上 |
| L8 | 进程/线程生命周期（fork/exec/exit） | 低（看 L3） | **转发（guest 内核原样）** | 同上 |
| L9 | fault 决策 / effect 记录 | — | **接管，但只记决策点** | 记录 effect（时间、随机、调度 pick），不记每条 syscall。实测决策点 fmod_ret 挂空函数 ≈ 0（mask4 1.08 µs/op vs plain 1.22） |
| L10 | 原子操作 / 内存序 / fence / 缓存一致性 / 推测执行 | 不可覆盖 | **永远硬件（单 vCPU 串行化）** | 不去"改写"内存模型，只靠单 vCPU + 串行执行证明确定性 |
| L11 | CPU 特性：RDRAND/RDSEED、TSC、PMU | 高 | **硬件 mask / hypervisor** | CPUID 隐藏 RDRAND/RDSEED（-cpu ...,-rdrand,-rdseed），TSC 轴由虚拟时钟/clocksource 管 |

## 一句话边界

**时间 / 随机 / 调度 / 中断定时 / 外部 IO 完成顺序** = 我们接管（放 guest 内核，最多 hypervisor 在 effect 边界）；
**其余全部 syscall、文件系统、网络栈（栈内）、进程生命周期** = 转发给真 Linux 内核，零拦截；
**内存序/原子性/缓存一致性/推测执行** = 硬件语义，不碰，用单 vCPU 串行化解决。

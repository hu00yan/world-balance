# detsim B — QEMU TCG icount 实测结果 + 确定性机制路线评估

线程 jam_01MB5DTD4FRHSWPC324GK79ZZZ · 2026-12-31 · 机器：egress-a（先）/ egress-b（后）
QEMU 8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.20) · guest kernel：Alpine `vmlinuz-virt` 6.6.134-0-virt
探针：静态 Go 程序当 `/init`（PID 1）：4 个 goroutine 做 `atomic.AddInt64` + `sync.Mutex` + `time.Sleep`
+ `clock_gettime(CLOCK_MONOTONIC/REALTIME)` + `RDTSC`（内联汇编）+ `getrandom(32)`，
把每一步喂进 SHA-256，最后串口打印 `H=<hex>`。源码在 `probe.cpp` / `rdtsc_amd64.s`。

---

## 0. 先给结论

1. **按计划原样跑，实验 1 挂了 10/10**（H 全不同）。根因可复现、可逐项归零：
   - RTC 读 host 时钟（`-rtc base=...` 未固定 → realtime + 初始熵不同）；
   - 默认设备（VGA、IDE CD-ROM 等）带来 host 时间相关的设备探测差异（`ata2: found unknown device`）；
   - watchdog 在 icount 的虚拟秒高速推进下打印 soft lockup（异步、内容随运行变化）。
   修掉这三点（`-rtc base=2000-01-01T00:00:00`、`-nodefaults`、`nowatchdog`），外加计划里已经写的
   `nokaslr random.trust_cpu=off clocksource=tsc` 和 `-cpu qemu64,-rdrand,-rdseed` 后：
   **10/10 同一 H**（egress-a 上共 15/15，egress-b 上 3/3 复核）。
2. **实验 2 record/replay 过了**：record 一次 + replay 3 次，4/4 同一 H
   （egress-a `e9510352…`、egress-b `d4d681b8…`，两台机器配置一致、hash 不同是因为机器不同——同机复核 3/3）。
   要 `-drive file=disk.qcow2,…` + `blkreplay` 给 vmstate 落盘，否则 record 直接报
   `no block device can store vmstate for snapshot`。
3. **实验 3（中途 savevm → loadvm 分支）：原版 QEMU 8.2.2 拒绝，自己打 2 个补丁后通过**。
   - 原版：record/replay 里 `savevm` 均被拒 `Record/replay does not allow making snapshot right now`；
     源码 `replay_can_snapshot() = mode==NONE || !replay_has_events()`（异步事件队列恒非空）。
   - 补丁 1（`replay/replay-snapshot.c`）：replay 模式下直接允许快照——replay 位置本来就在 vmstate 里
     （`ReplayState.file_offset/current_icount/...`，`replay_pre_save` 记 `ftell(replay_file)`，
     `replay_post_load` 里 `fseek` + `replay_fetch_data_kind()`）。
   - 补丁 2（`hw/i386/kvmvapic.c`）：replay 模式下 `vapic_enable_tpr_reporting()` 里
     `run_on_cpu()` 会和 vCPU 线程的 `replay_mutex_lock()` 死锁（gdb 栈已抓），
     改成 replay 模式下跳过（TCG 不用 KVM vapic）。
   - 结果（egress-b，自编 QEMU 8.2.2，`exp3.cpp`）：record 中途 QMP `stop` → `savevm s1` 成功；
     cont 跑到结束得 H0；`stop` + `loadvm s1` + cont 得 H1、再一次 H2：
     **H_record == H0 == H1 == H2 = `74b13db4c8bb98…`**，连跑两次结果相同。
   - 注意：`loadvm` 必须在 `QMP stop` 之后发（`run_on_cpu` 类工作要 vCPU 停着才能处理完）。
   - 没有块设备时仍要 orphan qcow2 盘 `-drive file=disk3.qcow2,if=none,id=rr` 存 vmstate。
4. **实验 4 SMP 摸底（预期被拒的确认 + 额外发现）**：
   - `-smp 2` + `rr=record` → `Record/replay: Record/replay feature is not supported for 'smp'`（硬拒）。
   - `-accel tcg,thread=multi` + `-icount`（有无 rr 都一样）→ `No MTTCG when icount is enabled`。
   - **`-smp 2` + 仅 icount（无 rr）能跑，但不一致**：2 次采样 H 就不同（mono0 15054.9 vs 14879.2），
     而且单次 2 分钟以上（smp=1 是 5 s）。ICount 的单线程 RR 轮转并没有带来 SMP 确定性。
5. **速度（回答「TCG 慢能不能 JIT 抽快」）**：TCG 本身就是 JIT。实测 icount 本体的额外开销很小：
   同样 boot→probe→poweroff，TCG 无 icount 4.4 s，TCG+icount shift=10 4.78 s；
   guest 内探针 elapsed：native 3.4 ms / KVM 4.65 ms / TCG 14.7 ms（≈4.3×）。
   真正慢的是「用软件翻译跑整个内核」（boot 4 s 里绝大部分是 kernel boot，不是 probe），
   不是每条指令计数——**所以「不逐指令计数、只在块边界/effect 点定时间」不会显著提速 TCG**；
   要速度要换 KVM（本机 AMD/NPT 可以）+ 合作式调度（Red Vice 式，effect 边界确定性）。
   icount 只是让虚拟时钟 = 指令数：shift=10 时虚拟时间比墙钟快 ~100×（52.8 s 虚拟 / 4.8 s 墙钟）。

---

## 1. 环境与探针

- 两台 boxd 机都是 **8×32G**，host CPU 暴露 `svm`（AMD）、`perfmon_v2`、`perfctr_core`；
  **没有 `vmx`**，`lscpu` 过滤 `ibs` 无结果 → **dhyve 跑不了（要 Intel VMX）**。
- egress-a 上 qemu 本来就有（8.2.2）；egress-b 上 `sudo apt-get -y install qemu-system-x86 qemu-utils` 装的同一版。
- `/dev/kvm` 存在；boxd 用户不在 kvm 组，但 `sudo -n qemu-system-x86_64 -accel kvm -cpu host` 可用（KVM 确认工作：
  guest dmesg `Hypervisor detected: KVM`, `kvm-clock`）。
- 内核：`https://dl-cdn.alpinelinux.org/alpine/v3.20/releases/x86_64/netboot/vmlinuz-virt`（10.8 MB）。
- initramfs：只装 `/init`（Go 静态二进制，1.3–1.4 MB）+ `go.mod`（Go 1.22+）；不用整个 Alpine rootfs。
- 探针细节：4 个 goroutine × 20000 次 `atomic.AddInt64`，每 2000 次混入
  `clock_gettime(1)`、`RDTSC`、lock/unlock；每 5000 次 `time.Sleep(100µs)`；
  开头/结尾各混入 `CLOCK_REALTIME`、32 字节 `getrandom`；`H` = 所有事件 + 4 个 worker hash 的总 SHA-256。
  PID 1 结束时 `reboot(LINUX_REBOOT_CMD_POWER_OFF)`（ACPI → QEMU 退出，`-no-reboot`）；
  `detsim_forever` 在 kernel cmdline 时改为死循环（给 QMP 分支测试留活口）。

### 复现命令（egress-a / egress-b 通用）

```bash
cd ~/detsim-b
# 构建
GOOS=linux GOARCH=amd64 CGO_ENABLED=0 go build -trimpath -ldflags='-s -w' -o init .
mkdir -p irdir && cp init irdir/init
(cd irdir && echo init | cpio -o -H newc | gzip -1) > initramfs.cpio.gz

runqemu() {
  qemu-system-x86_64 -machine pc -accel tcg,thread=single -smp "${SMP:-1}" -m 512 \
    -display none -no-reboot -nodefaults -monitor none \
    -rtc base=2000-01-01T00:00:00 \
    -kernel vmlinuz-virt -initrd initramfs.cpio.gz \
    -cpu qemu64,-rdrand,-rdseed -net none \
    -append "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog" "$@"
}
# 实验 1：10 次
for i in $(seq 10); do runqemu -icount shift=10,sleep=off,align=off -serial file:e1_$i.log; done
grep -h '^H=' e1_*.log | sort | uniq -c      # -> 10 次同一个 H
# 实验 2：record + 3 次 replay（要 blkreplay 存 vmstate）
qemu-img create -f qcow2 disk.qcow2 64M
DRV='-drive file=disk.qcow2,if=none,id=img-direct -drive driver=blkreplay,if=none,image=img-direct,id=img-blkreplay -device ide-hd,drive=img-blkreplay'
runqemu $DRV -icount shift=10,sleep=off,align=off,rr=record,rrfile=r.log,rrsnapshot=init -serial file:rec.log
for i in 1 2 3; do runqemu $DRV -icount shift=10,sleep=off,align=off,rr=replay,rrfile=r.log,rrsnapshot=init -serial file:rep_$i.log; done
grep -h '^H=' rec.log rep_*.log | sort | uniq -c  # -> 4 次同一个 H
# 实验 4：SMP
SMP=2 runqemu -icount shift=10,sleep=off,align=off -serial file:e4_1.log   # 跑得动，~2+ 分钟，且 H 不一致
SMP=2 runqemu $DRV -icount shift=10,sleep=off,align=off,rr=record,rrfile=r4.log,rrsnapshot=init  # 被拒
```

---

## 2. 实验 1：逐条数据（为什么一开始 10/10 不一致）

按报告模板跑（无 `-rtc`、默认设备、无 `nowatchdog`）的 10 次：

| run | mono0（虚拟秒） | real0（unix 秒） | H |
|---|---|---|---|
| 1 | 546.809 | 1798700748.17 | c2e00272… |
| 2 | 547.067 | 1798700753.24 | 195e54f6… |
| … | … | … | 10 个全不同 |
| 10 | 557.050 | 1798700800.24 | 6da02494… |

两次运行的日志 diff（去时间戳前缀后）第一处分歧：
- `rtc_cmos 00:05: setting system clock to 2026-12-31T07:01:12 UTC` vs `…07:01:17 UTC` → RTC 取 host 时间；
- `pci 0000:00:00.0: quirk_passive_release took 28956 usecs` vs `27577 usecs`；
- run2 多一行 `ata2: found unknown device (class 0)`；
- `watchdog: BUG: soft lockup - CPU#0 stuck for 25s!`，RIP/栈随运行变化（而且它本身是 icount 虚拟时间跑得太快
  触发的，会在 boot 中途打断、改变指令路径）。

修复后的配置（**9 处改动**：`-rtc base=2000-01-01T00:00:00`、`-nodefaults`、`nowatchdog`，以及列表里
`nokaslr random.trust_cpu=off clocksource=tsc`、`-cpu qemu64,-rdrand,-rdseed`、`-net none`、
`shift=10,sleep=off,align=off`、单线程 TCG、`-smp 1`）：

| 机器 | 次数 | 结果 |
|---|---|---|
| egress-a（第 1 轮 5 次 + 第 2 轮 10 次） | 15 | 15/15 同一 H `12fd4a7e9f3837d2c3e38f758503300884ed71d5f6d5a890254b2b8e65420156` |
| egress-b | 3 | 3/3 同一 H `d998e81a4f7c43de754e9219fec5ecd89826727734d7e392b28397691b4dfd3d` |

同一配置重跑耗时：~5.0 s/次（boot ~4.3 s + probe ~0.7 s wall）。
说明：e1c 与 e1b 的 H 一致；两台机器之间 H 不同（不同 host CPU 的 CPUID/时序/不同运行时刻的 host 时间写入 dmesg 等），所以「同 seed 一致」是**同机同配置**的一致。

---

## 3. 实验 2：record/replay

- 无块设备时：`qemu-system-x86_64: no block device can store vmstate for snapshot` + `Could not create snapshot for icount record`（QEMU 需要一个块设备存 vmstate；报告里那句 `-snapshot` 不适用于 record）。
- 加 `-drive file=disk.qcow2` + `blkreplay` + `ide-hd` 后成功。
- egress-a：record `e9510352…`；replay1/2/3 全 `e9510352…`（3/3，等于 record）。
- egress-b：record `d4d681b8…`；replay1/2/3 全 `d4d681b8…`（3/3）。
- replay 起点由 `rrsnapshot=init` 的 vmstate 快照恢复（record 一开始自动建）；只 replay 若干次一致，说明整条事件回放链（timer/APIC/clock/随机）工作。

---

## 4. 实验 3：savevm/loadvm 分支（原版失败 → 打补丁后通过）

### 4.1 原版 8.2.2 的失败与定位

尝试了三条路（`exp3.cpp / exp3.cpp / exp3.cpp / exp3.cpp / exp3.cpp`，都在 handoff 里）：
1. replay 中途：`QMP stop` → `savevm s1`：`Error: Record/replay does not allow making snapshot right now. Try once more later.`
2. replay 中途循环 60 次 cont→stop→savevm：全部失败。
3. record 中途：先 stop、停 0.15 s 再 savevm，20 次重试也是同一句错。

源码定位（QEMU v8.2.2）：
```c
// replay/replay-snapshot.c
bool replay_can_snapshot(void) {
    return replay_mode == REPLAY_MODE_NONE || !replay_has_events();
}
// replay/replay-events.c
bool replay_has_events(void) { return !QTAILQ_EMPTY(&events_list); }
```
`events_list` 是异步事件队列（BH / block / input…）；只要队里有待写入日志的事件，快照就会被拒。
在 icount+blkreplay 的 boot/probe 里，该队列始终非空，所以整个运行窗口内都拿不到快照。
起点 `rrsnapshot=init` 走的是 `replay_vmstate_init()`（在执行开始前调用 `save_snapshot`），
那时队列为空，所以能成。

### 4.2 两个补丁 + 结果（自编 QEMU 8.2.2，egress-b）

自编：`https://download.qemu.org/qemu-8.2.2.tar.xz` → `./configure --target-list=x86_64-softmmu
--disable-docs --disable-tools --enable-debug --disable-werror` → `ninja -C build -j8`（~4 分钟，8 核）。

补丁 1 — `replay/replay-snapshot.c`：
```c
bool replay_can_snapshot(void)
{
    if (replay_mode == REPLAY_MODE_PLAY) {
        return true;          /* patched: replay position is in vmstate (file_offset etc.) */
    }
    return replay_mode == REPLAY_MODE_NONE || !replay_has_events();
}
```
补丁 2 — `hw/i386/kvmvapic.c` `vapic_enable_tpr_reporting()`：replay 模式直接 return。
原因（第一次跑补丁 1 后 loadvm 挂住，gdb 抓栈）：主线程（QMP `human-monitor-command` → `hmp_loadvm`
→ `loadvm` → `vapic_post_load` → `vapic_enable_tpr_reporting` → `run_on_cpu`）等 `qemu_work_cond`，
vCPU 线程 `rr_cpu_thread_fn` 卡在 `replay_mutex_lock()` → 互锁。TCG 下 vapic 的 TPR 报告本来也用不着。

实验（`exp3.cpp`，盘用 orphan qcow2 `-drive file=disk3.qcow2,if=none,id=rr`）：
```
RECORD H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
SAVEVM OK attempt 0 ''
BRANCH0 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
LOADVM: (ok)
BRANCH1 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
LOADVM2: (ok)
BRANCH2 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
VERDICT record==b0==b1==b2: True
```
连跑两次完全一致（同一 H）。做法：replay 跑到中途（看到 `PROBE_START` 后 sleep 0.3 s）QMP `stop` →
`savevm s1`（首次即成功）→ `cont` 到结束得 H0 → `stop` → `loadvm s1` → `cont` 得 H1 →
再 `stop` → `loadvm s1` → `cont` 得 H2。`loadvm` 要在 `stop` 之后发（否则 vCPU 一侧的 work 处理不完）。
补丁文件：`qemu-8.2.2-detsim-b.patch`（handoff 同目录）。
**「快照=状态+未决 effect」的语义**（§9）由此在 QEMU 上有了最小实现：快照存了 VM 状态 + replay 位置
（file_offset + ReplayState），loadvm 后从该指令点重放。

---

## 5. 实验 4：SMP 摸底

| 命令 | 结果 |
|---|---|
| `-smp 2 -icount shift=10,sleep=off,align=off`（无 rr） | 能跑；单次 2+ 分钟（smp=1 的 ~25×）；2 次采样：mono0 `15054.93` / `14879.24`，H `aa880f6e…` / `42c96b25…` → **不一致** |
| `-smp 2 … rr=record` | 启动即报错：`Record/replay: Record/replay feature is not supported for 'smp'` |
| `-accel tcg,thread=multi -smp 1 -icount …`（有无 rr 一样） | `-accel tcg,thread=multi: No MTTCG when icount is enabled` |

结论：QEMU 主线上 SMP 的确定性 + 回放是空白；要 SMP 只能打 2023 年的 RFC patch（未合入，需 2–6 人周）
或换 dhyve/自研硬件路线（本机 AMD 无 VMX，dhyve 跑不了）。

---

## 6. 性能（回答「TCG 慢，能不能 JIT 抽快」）

同一探针、同一内核、单 vCPU，wall = 整次 QEMU 从启动到退出（含 kernel boot ~4 s）；elapsed = 探针内
`time.Since`（guest 时钟；icount 下是虚拟时间，不能跟墙钟直接比）/ 或 host 原生。

| 方式 | wall | 探针 elapsed（guest 时钟） |
|---|---|---|
| native（直接跑 `./init`，host） | 6 ms | 3.4 ms（2.4–3.5） |
| KVM（`sudo … -accel kvm -cpu host`，真 KVM，guest dmesg 确认） | 3.88 s | 4.65 ms |
| TCG 无 icount | 4.38–4.55 s | 14.7 ms（13.8–14.9） |
| TCG + icount shift=10 | 4.78 s | 52.8 s（虚拟；≈100× 墙钟） |
| TCG + icount shift=5 | 2.53 s | 0.104 s（虚拟） |
| TCG + icount shift=3 | 3.12 s | 24.2 ms（虚拟） |
| TCG + icount shift=0 | 8.68 s | 3.47 ms（虚拟；sleep 需巨量指令等 timer） |

要点：
- **TCG 本身就是 JIT**（TB 翻译 + 缓存执行）；慢是相对原生「解释执行内核 + 设备模型」的固定开销，
  不是「没 JIT」。本探针（原子计数 + syscall + 取时 + 哈希）TCG/native ≈ 4.3×；整机 wall 被 boot 主导
  （TCG 4.4 s vs KVM 3.9 s——boot 时两者差别没想象的大）。
- **icount 额外 tax 在这个负载只有 ~8%**（4.78 vs 4.4 s）；换 `shift=5` 比无 icount 还快（定时器更早触发、
  路径更短）。所以「把时间挪到块边界/中断边界来提速」对 TCG 收益很小；真正值得做的是**不逐指令定时间**的
  语义：只在 effect 点（syscall/MMIO/hypercall）要时间，KVM 也能跑。
- 速度+确定性的可行组合：
  1. **KVM + 合作式 effect 边界**（Red Vice 式，AMD KVM 可用）：guest 在 yield 点（HLT/cpu_relax → hypercall）
     把控制权交回，handler 决定虚拟时间/中断注入；不抢占 → 不能制造纯用户态数据竞态，但能跑真内核、接近原生速度。
     它对应 §7 的 algebraic effect 模型。
  2. **硬件退休指令计数**：Antithesis/dhyve 靠 Intel VMX 的 precise PMU 计数；本机是 AMD（只有 `svm`,
     `perfmon_v2`, `perfctr_core`，无 `ibs`），AMD IBS 是采样（随机采样、非精确中断），
     不能用它做确定性时间。→ 在这两台机器上硬件计数器路线**不可用**。
  3. **TCG 无 icount + guest 内核把时间/随机/中断都做成显式 hypercall effect**：TCG JIT 速度（4.4 s boot）+ 确定性，
     不依赖指令计数；代价是 guest 内核要改（下面 §7/§8）。

---

## 7. eBPF vs 改 QEMU 设备模型 vs 改 guest 内核源码

### 7.1 eBPF 能做什么（guest 内核里，6.x）
- `fmod_ret` / kprobe / raw_tp / trampoline：在 BTF 存在时修改指定函数返回值（`BPF_MODIFY_RETURN`，
  需要函数在 `ALLOW_ERROR_INJECTION` 白名单 / 可 fmod_ret 的 kfunc）。
- `sched_ext`（6.12+）：可写 BPF 调度器类选 task 顺序；cgroup/BPF 钩子；`bpf_override_return` 改 syscall 返回。
- 确定性事件记录：`raw_tp/sys_enter/sys_exit`、`tp/sched/sched_switch`、`kprobe` → 环形缓冲记
  「时间+事件」，开销小，不需要改内核。

### 7.2 eBPF 的硬墙（为什么它当不了确定性底座）
- **vDSO 绕过 syscall**：`clock_gettime/gettimeofday/time` 在 vDSO 里读数据页，eBPF 挂不到；
  `RDTSC` 是**指令**不是函数，fmod_ret/kprobe 完全碰不到（guest 读 TSC 只能靠 hypervisor 或改内核 TSC/时钟源）。
- **内联/静态函数**：`inlined` 或没有 BTF 的函数挂不上；内核热路径里很多时间是内联的。
- **内存序 / 原子**：`lock` 前缀、`lfence` 等不可注入。
- 调度：sched_ext 可以选择下一个 task，但中断/定时器触发的**抢占时刻**仍由虚拟时间决定，
  单靠 sched_ext 得不到「指令级确定性」。
- fmod_ret 对多调用点/可变参数函数语义容易出偏差；调试靠 BTF 与内核版本强绑定。

### 7.3 改 QEMU 设备模型 vs 改 guest 内核源码
- QEMU 设备模型：QEMU 已把 timer/clock 绑到 `QEMU_CLOCK_VIRTUAL`（icount 下 = 指令数），
  且 record/replay 已经拦截了设备事件（blkreplay、filter-replay、input、时钟）。
  → **单 vCPU 下设备侧基本够用**；问题在 SMP 和多事件队列（§4/§5），不是设备模型。
- guest 内核源码（我们可改的来源）：
  1. 时间：`arch/x86/kernel/tsc.c`、`clocksource`、pvclock/`CLOCK` 读、vDSO 的 `__vdso_clock_gettime` → 改成读
     hypervisor 共享页 / hypercall。
  2. 随机：`drivers/char/random.c` 初始种子固定（ChaCha20 key 由 handler 定），`getrandom` 走 effect。
  3. 调度：单 vCPU 下现在是确定的；多 vCPU 需要确定性调度（单线程 RR 轮转 + 虚拟时间片；
     或 hypercall yield 的合作式）。
  4. 中断：APIC/IOAPIC 虚拟化——QEMU 已给 icount 下确定注入；若要 effect 模型，把 timer 中断也做成
     「handler 在 effect 点注入」。
  5. 设备：virtio 队列的 completion 也做成 effect（handler 决定何时完成）。
  - 这就是「根本而正确」的改造点，量级：几百到 2–3 千行内核补丁（集中在一个 paravirt effect 驱动 + vDSO 改写 + 调度/timer 钩子），
    不是重编整个内核去 eBPF（把整个 kernel 编成 BPF 目前只是研究/演示性质，驱动生态、DMA、复杂 C 代码都跑不了，
    不应作为底座）。

### 7.4 结论（对 Tenghu「eBPF 化」方向）
**eBPF 适合当「确定性注入/观测层」，不适合当「确定性底座」**：
- 观测/注入（trace、fault inject、覆盖、抓事件流）：eBPF 很划算，不用改内核一编译就生效。
- 把 rdtsc/时钟/随机/中断「抹平」：**必须**改内核源码（vDSO + rdtsc 指令）或由 hypervisor 做（QEMU icount 已经做死）；
  eBPF fmod_ret 只能补 `getrandom` 之类非内联函数这一小口。
- 相比「改 QEMU 设备模型」，改 guest 内核 + 用 hypercall effect 边界更划算，且天然对接 §8 的 effect 模型；
  QEMU 设备侧的活只需要做「事件队列/快照」这类。

---

## 8. ARM64 vs AMD64 的差异与额外工作

| 维度 | AMD64（实测） | ARM64（评估） |
|---|---|---|
| 启动 | bzImage + initramfs（`-kernel`） | `Image` + DTB（`-machine virt`/`-kernel`+`-initrd`），UEFI 可能需要 AAVMF |
| 时钟源 | TSC（`RDTSC`/`RDTSCP`）、HPET、ACPI_PM、kvm-clock/tsc clocksource；vDSO 用 `rdtsc` + pvclock 页 | 通用定时器 `CNTVCT_EL0`/`CNTPCT_EL0` + `CNTV_CTL/CVAL`；vDSO 直接读 `cntvct_el0`；无校准循环 |
| 中断控制器 | LAPIC + IOAPIC/MSI；PIC 兼容 | GICv2/v3（distributor/redistributor）、SGI/PPI；需 `-machine virt` 的 GIC 模拟 |
| SMP 启动 | APIC INIT-SIPI-SIPI | PSCI `CPU_ON`（QEMU 模拟） |
| QEMU icount | 实测可用，TSC 跟 icount 虚拟时间 | QEMU 文档列 AArch64 支持 icount + record/replay；**未在本机跑**（egress-a/b 未装 qemu-system-aarch64） |
| 是否要额外工作 | — | ① 换 `qemu-system-aarch64`/镜像（arm64 kernel）；② 探针里 `RDTSC` 换成 `mrs cntvct_el0`（或 `clock_gettime`）；③ 验证 ARM64 的 icount 下 `cntvct`/timer 是否和 x86 一样确定（预期是，QEMU 通用定时器基于 virtual clock）；④ PSCI/GIC 在 record/replay 的事件是否进日志（文档说 aarch64 支持） |
| 语义差异 | 用户态可见语义（system call、时钟 API）一致；「标准语义很简单」这句成立 | 同上；差异集中在内核里边角（timer/counter 总线） |

另外：如果 guest 内核是我们改的（effect 化），两个架构的「语义差」只在 arch 适配层（vDSO 取时指令、
timer 中断入口、PSCI yield hypercall），上层 effect 协议可以完全一样 → 写一套 for both。

---

## 9. Algebraic effect 模型在这条路线上的落地

**把非确定性建模成 effect，handler 决定结果，可挂起（=捕获 continuation）：**

| Effect | 在 QEMU/VMM 路线上的落点 | handler 决定什么 |
|---|---|---|
| Time（`clock_gettime`、`RDTSC`、`CNTVCT`、timer） | hypervisor 虚拟时钟（icount 或共享页）；guest vDSO/时钟源改写为读 handler 提供的时间 | 当前时间、是否让时间暂停、timer 到期 |
| Random（`getrandom`、boot-time 熵） | 内核 RNG 种子由 handler 注入；syscall effect | 种子/每字节 |
| Sched/Yield（`schedule`、`futex`、`HLT`、`cpu_relax`） | 单 vCPU 内为 kernel 调度；多 vCPU 用 hypercall yield（Red Vice 式）或确定性 RR | 下一个跑谁、时间片 |
| IO（块、串口、console） | `blkreplay`/virtio 队列 completion effect；handler 决定完成时刻与数据 | 读写的数据、延迟、错误注入 |
| Net（收发） | QEMU filter-replay；packet 作为 effect：出包缓冲，入包由 handler 造 | 包内容、何时到 |
| Interrupt/外部事件 | QEMU 在 instruction count 边界投；或 handler 仅在自己的 effect 点注入 | 注入哪些中断、何时 |

**continuation 在哪捕获（核心问题）**
- 不在语言/用户态：不要求被测程序改代码或换运行时。
- 在 **guest↔hypervisor 边界**：guest 内核把上述全部 nondet 源收敛到「effect 点」：
  一个专门的 hypercall / MMIO 寄存器（比如 `vmcall 0xEFF` 或 virtio-effect 设备）；
  每次发 effect 前，vCPU 处于可保存的静止点（单 vCPU、无在途 DMA）。
  - 「挂起」= 在 effect 点停住 vCPU，保存：RAM（COW）+ CPU 寄存器 + 设备状态 + replay 日志位置 + 尚未答复的 effect。
  - **快照 = 状态 + 未决 effect**。
  - **fork** = 复制该快照（copy-on-write 内存），给同一个未决 effect 提供不同返回值/事件序列 → 不同分支继续。
  - **回滚** = 丢弃该分支之后的 effect 轨迹（已经发给 handler 但尚未 commit 的效果丢弃）。
- 需要内核配合：是的——要把「隐式 nondet」变成「显式 effect」（vDSO 时间、timer 中断、RNG、调度点）。
  这跟 §7.3 是同一份补丁；eBPF 可以在原型阶段先挂 `sys_enter`/`kprobe` 观察哪些 effect 点发生（不改内核），
  稳定后固化进内核（paravirt 驱动）。
- **不是从头重放的录制器**：handler 在 effect 点是第一类接口：
  可以查表（record/replay）、可以随机/变异（探索）、可以在某个 effect 点选择「不回答，挂起」→ 快照/分叉、
  可以注入故障；effect 日志只是 handler 的一种策略（回放策略）而非唯一形态。

**不可逆副作用怎么办**
1. **写外部世界**（socket 发出、外存写入、终端输出、写共享盘）：不直接做，变成 effect：
   - 出方向先缓冲成 `Pending`，handler 决定「丢弃/重放/落盘」；分支只在 **commit 点**（测试判定为「有意义的路径」）
     才真正对外提交，其它分支丢弃。磁盘用 COW overlay（fork 时各自一份 overlay），commit 时才合并/落盘。
   - 对必须真实发生的（如向真实服务发请求）：在分支外只允许「观察/读」；写动作在 effect 层挂起，
     等分支汇合后只放行一个（two-phase / 写入屏障）。
2. **墙钟时间流逝**：不可逆，但虚拟时间可以停，所以没有这个问题——时间 effect 由 handler 给。
3. **对人/外部系统不可撤回的**（发邮件、支付、删远端数据）：effect 层加 **capability 标记**，
   handler 必须显式「授权」才真的执行（默认拒绝/只记录）。我们的 DST 原型里：外部都 mock，这类 effect 只记录不执行。
4. **不可逆但可观测的**（打印到的日志、trace）：在分支里带 branch-id 标签落盘，回滚时标 invalid，不删（审计用）。

---

## 10. 这条路线到「同 seed 100 次一致 + 快照恢复一致」还差什么 / 工作量

| 项 | 现状（实测） | 还差 | 量级 |
|---|---|---|---|
| 单 vCPU 同 seed 一致 | 15/15（修完配置） | 100 次复核（便宜，~8 分钟） | 0 |
| record→replay 一致 | 3/3 两次机器 | 网络/块设备路径（filter-replay、guest 驱动写盘） | 1–2 天 |
| 中途快照/分支 | 原版拒；**2 个补丁后 record==b0==b1==b2 通过**（egress-b，自编 8.2.2） | 把补丁整理成正式 patch；验证多分支、加网络/块设备 | 0（已打通）→ 1 天整理 |
| SMP 确定性 | 被拒 + icount-only 不一致 | RFC patch 或自研 | 2–6 人周（不定） |
| 无指令计数的 effect 级确定性 | 未做 | guest 内核 paravirt effect 驱动 + vDSO 改写 + KVM 合作式调度 | 1–3 人周原型 |
| 覆盖反馈 | 未测（QEMU `-plugin drcov/bbv` 现成） | 接 `-plugin drcov` | 0.5 天 |

**建议排序**：先把单 vCPU QEMU 基线钉死（含 100 次复跑、record/replay 扩展到带盘/网络），
同时修掉 QEMU 8.2 的快照缺口（升级/小 patch）拿到「快照=状态+effect」的实测分支；
SMP 和速度问题用「guest 内核 effect 化 + KVM 合作式」那条路解决（那才是根本解，eBPF 在这里做观测/注入工具）。

---

## 11. 文件

- `probe.cpp`, `rdtsc_amd64.s` — 探针（Go，静态）
- `exp3.cpp/exp3.cpp/exp3.cpp/exp3.cpp/exp3.cpp` — 快照/分支 QMP 实验脚本
- `exp4.sh`, `exp5.sh` — SMP 与性能脚本
- `results.txt` — 关键原始数字摘录
- 虚拟机上的工作目录：`egress-b:~/detsim-b/`（以及 egress-a 同目录）；`r3.log` 等 replay 日志约 2.5 MB

# Kernel upgrade 6.12.99 → 6.18.71 (LTS) — measurement record 2027-01-01

Status: **ported and measured green.** The 6.18.71 tree builds, the patch set
forward-ports, and every single-thread kernel-lane gate reproduces the 6.12.99 pins
(A4 / seed 2 / TTL / ablations / formal). The SMP seeded-sched_ext workload
(`workload_mt` + `detsched2`, `-smp 4`) now matches the 6.12 pins on both x86 and
arm64 too — the earlier "nondeterminism" was a BPF DSQ-ID build bug, see §5.
`docs/dependencies.md` §2.2 keeps **6.12.99** as the active pin pending the crew
switch decision; 6.18.71 is recorded as the candidate with its sha256.

## 1. Tarball and pin

kernel.org `releases.json` on 2027-01-01 lists the longterm lines
`6.18.71` (released 2026-12-23), `6.12.124`, `6.6.167`, `6.1.197`, `5.15.227`, `5.10.276`.
6.18 is the newest LTS.

```
linux-6.18.71.tar.xz
sha256 d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536
```

Built on egress-a (x86_64, 8 vCPU, KVM): 6.18.71 bzImage with the 6.12 config
(`make olddefconfig`; only new unrelated options defaulted) plus the scripted patches
and `apply_scx_618_patch.cpp`. The arm64 tree compiles with the arm64 recipe
(defconfig + the Kconfig list in `kernel/arm64/README.md`).

## 2. Forward-port of the patch set (§5.1 of the playbook)

| Patch | File / hunk on 6.18.71 | Result |
|---|---|---|
| x86 vDSO clock | `arch/x86/include/asm/vdso/gettimeofday.h:264` — `arch_vdso_clocksource_ok()` **parameter type renamed** `const struct vdso_data *vd` → `const struct vdso_clock *vc`. `arch/x86/entry/vdso/vclock_gettime.c` `__vdso_time` unchanged. | patched; `apply_patches.cpp` tries both signatures |
| timekeeping whitelist | `kernel/time/timekeeping.c` `EXPORT_SYMBOL_GPL(ktime_get_real_seconds);` unchanged | applies as-is |
| arm64 vDSO | `drivers/clocksource/arm_arch_timer.c` `vdso_default` and `arch/arm64/kernel/vdso/vgetrandom.c` | anchors unchanged; applies as-is |
| kernel RNG (5 files) | `include/linux/sched.h`, `include/linux/random.h`, `drivers/char/random.c` 3 hunks, `kernel/fork.c`, `fs/proc/base.c` (2) | **one hunk needed a new anchor**: in `drivers/char/random.c:543` `get_random_bytes_user()` changed `u32 chacha_state[CHACHA_STATE_WORDS];` → `struct chacha_state chacha_state;` (and `.x[4]` access). The script carries both headers (the 6.12 variant and the 6.18 variant); the detsim branch is inserted after the `iov_iter_count` early return. All other RNG hunks apply unchanged (including the `get_random_##type` batched macro). |
| sched_ext BPF ABI | `kernel/a2/src/detsched.bpf.c`, `kernel/a4/src/detsched2.bpf.c` | 6.18 renamed kfuncs `scx_bpf_dispatch` → `scx_bpf_dsq_insert`, `scx_bpf_consume` → `scx_bpf_dsq_move_to_local`; `struct sched_ext_ops` fields unchanged. Sources now build under `-DDETSIM_SCX_618` with the new names. Two extra 6.18 changes were needed (below). |
| sched_ext yield model | `kernel/sched/ext.c` `set_next_task_scx()` | 6.18 keeps a running task `SCX_TASK_QUEUED`, so `put_prev_task_scx()` re-enqueues on `sched_yield`, and `balance_one()` keeps `prev` if `prev->scx.slice` is non-zero. The enqueue callback now zeroes `p->scx.slice` on `enq_flags == 0` (yield) so the switch happens; `scx_bpf_kick_cpu(0, SCX_KICK_IDLE)` had to be dropped (it caused ~160 ms stalls per yield: A4 run went 16 s → 0.1 s). `apply_scx_618_patch.cpp` restores `p->scx.slice = SCX_SLICE_INF` in `set_next_task_scx()` after picking, otherwise a dispatched task carries slice 0 and is tick-preempted. |
| pt_regs / BPF loader | `kernel/a4/src/detsim_eff.c` | no change: x86 `rdi` +112 / syscallno +120 and the `fmod_ret __x64_sys_time`, kprobe clock_nanosleep/nanosleep attach messages are identical (`EFF fmodret=__x64_sys_time ok`, `EFF kprobe=clock_nanosleep ok`). `detsched*.bpf.o` rebuilt with clang-18 against a fresh BTF `vmlinux.h` (`bpftool btf dump file vmlinux format c`). |

Loaded/working in the 6.18 guest:
`random: detsim_rng: seed=0x1 scope=global`, `sched_ext: BPF scheduler "detsched" enabled`,
`EFF_ATTACH seed=1 mask=13` with fmod_ret + both kprobes attached.

## 3. Acceptance battery — measured on egress-a (x86 KVM, FTLC 0.6.1)

All runs: `-smp 1 -m 1024 -enable-kvm -cpu host`, `ds.seed=1 ds.mask=13 ds.scx=1
detsim_rng.seed=1`, `workload` / `workload_ttl`, kernel `bzImage.618`.

| Gate | Runs | Result |
|---|---|---|
| A4 integration seed 1 | 100 | **100/100 `ccaf76fe843c8580`** (matches 6.12.99 pin) |
| A4 seed 2 | 20 | **20/20 `7324d7c671fed1c5`** (matches pin) |
| TTL seed 1 | 100 | **100/100 `TTL ok=1 loops=595 bad=0 ns_ok=1 abs_ok=1 hash=162380f3d28e8884`** (matches pin) |
| TTL seed 2 | 20 | **20/20 `a10eb6fe43382b10`** (matches pin) |
| no clock rawtp (mask 12) | 10 | 10 distinct hashes (nondeterministic) |
| no timer effect (mask 5) | 10 | 10 distinct |
| no kernel RNG (no `detsim_rng.seed`) | 10 | 10 distinct |
| no sched_ext (`scx=0`) | 10 | 10 distinct |
| no fmod_ret time (mask 9) | 10 / 4 spaced | 3 distinct in 10 unspaced; 4/4 spaced distinct |
| no vDSO patch (`bzImage.618.novdso`) | 10 / 6 spaced | 3 distinct in 10 unspaced; **6/6 spaced distinct** |
| `make formal` (`WB_REQUIRE_CBMC=1`, FTLC 0.6.1) | — | `verify: ALL OK`; lake build OK, zero `sorry`; CBMC 10/10 harnesses proved (238 assertions) |
| `harness/tests/sanity.sh` | — | **25 passed, 0 failed** |
| `./demo.sh` | — | `demo: OK in 1s` |
| **MT `workload_mt` + `detsched2` `-smp 4`** | mode 0 / mode 2 | **PASS — 10/10 each, matches pins (§5)** |

The A4/seed2/TTL/ablation runs used FTLC 0.6.1-built `detsim_eff`/`workload*` on the
6.18.71 build; the hashes are from this build, not carried over.

Additional gates measured after the MT diagnosis (same 6.18.71 build):

| Gate | Result |
|---|---|
| Speed, full stack (`mask13 + scx + RNG`, `mitigations=off pti=off`, 500k ops) | guest `GUEST_T0..T1` **0.79 / 0.80 / 0.80 s** (3 runs), checksum `3d2bd145c21fde29`; vs host-native `/dev/shm` baseline 1.713 s = **0.46–0.47×** (6.12.99 was 1.06 s / 0.62×); default mitigations 2.41 s |
| Fault arms x86 (1 run each, `workload_faults`, seed 1) | none `1ff080d307db2d5c`; clock.jump `0ed263fcd7f4bd5e` (t0 1700001005); disk.errno `f79b4dd74467f35d` (open=-1); net.loss `3b022c10b087886b` (recv=-1); pause `1ff080d307db2d5c`; all.seed `b290ffd70b49b128` |
| arm64 HVF parity (OrbStack build, `-M virt -accel hvf`, 6.18.71 Image) | A4 **10/10 `ccaf76fe843c8580`**, TTL **10/10 `162380f3d28e8884`**, seed 2 5/5 `7324d7c671fed1c5`; fault-arm hashes identical to x86 (none/clock.jump/disk.errno/net.loss/pause/all all match) |
| eBPFOS 4 arms | **not re-run**: its kernel pin is eBPFOS 7.1.8 (`ebpfos-linux @342807e`), independent of this 6.18 bump, and the 1.6 GB release bundle is not cached on egress-a. |

Option 3 (upstream scx reference pattern) was also tried on MT: `SCX_OPS_ENQ_LAST`
plus a `.yield` callback returning false on the 6.18 kernel still gives different
mode-0 hashes between two identical runs.

Option 1 rewrite attempt (2027-01-01) — still diverges, recorded as the named 6.18 gap.
Tried on 6.18.71: `.yield` callback, `.tick` callback restoring a 1 s slice, restoring
`SCX_SLICE_INF` on pick via `kernel/sched/ext.c` (and without that core hunk), routing
non-target tasks out of `SCX_DSQ_LOCAL` into a private DSQ, forcing `select_cpu`→0 for
every task, and disappearing the yield slice-zeroing. Reduced reproducer found:

- `rtest`: 2 affinity-pinned (CPU0) threads, 64 iterations of non-atomic
  `v=acc; h=(h^v)*P; acc=v+(i&7)+1; sched_yield()`. Same-seed-twice gives a different
  `racy_h` in ~1/8 runs (`161721410fa57501` usual, occasionally `6b7379c028a11534`),
  while `ord`/event order stays identical in the small `workload_mt` family test
  (`racy` subset: `oh=e18f62689cb1a483` both runs, `rh` differs). That means a CPU0
  thread is still being interleaved mid-iteration on rare runs even when yield is a
  no-op and the tick restores a large slice.
- Full `workload_mt` first differs at log record ~105 (mutex worker `k=20 t=0 i=6`
  vs producer/consumer `k=10 t=0 i=23`); per-event clock/RNG values are identical,
  only order varies.

This points to a 6.18 sched_ext core semantics/race around running-task re-enqueue
rather than the DSQ/priority logic, so a BPF-only rewrite does not close it; the next
bump needs a core-level fix/diagnosis (e.g. `sched_switch`/`scx` event tracing on the
divergent run) or staying on 6.12 for the MT lane.

## 4. Repro recipe (x86)

```sh
cd ~/wb-kernel-6.18
tar xf linux-6.18.71.tar.xz
S=~/world-balance/kernel
FTLC=~/ftlc-061
$FTLC -O2 -o /tmp/apply_patches $S/laneA/src/apply_patches.cpp && /tmp/apply_patches linux-6.18.71/
$FTLC -O2 -o /tmp/apply_rng $S/a3/src/apply_rng_patch.cpp && /tmp/apply_rng linux-6.18.71/
$FTLC -O2 -o /tmp/apply_a64v $S/arm64/src/apply_arm64_vdso_patch.cpp && /tmp/apply_a64v linux-6.18.71/
$FTLC -O2 -o /tmp/apply_a64m $S/arm64/src/apply_arm64_misc_patch.cpp && /tmp/apply_a64m linux-6.18.71/
$FTLC -O2 -o /tmp/apply_scx618 $S/a4/src/apply_scx_618_patch.cpp && /tmp/apply_scx618 linux-6.18.71/
# config: copy the 6.12 config or defconfig + the Kconfig list, then
make -j8 bzImage
# vmlinux.h + BPF objects (clang-18, research exception)
linux-6.18.71/tools/bpf/bpftool/bpftool btf dump file linux-6.18.71/vmlinux format c > bpf/vmlinux.h
clang-18 -O2 -g -target bpf -D__TARGET_ARCH_x86 -DDETSIM_SCX_618 -I bpf \
  -I linux-6.18.71/tools/sched_ext/include -c detsched.bpf.c -o detsched.bpf.o
# same for detsched2.bpf.c; initrd = kernel/a4/src/build.sh with the 6.18 bzImage
```

## 5. Earlier "MT blocker" was a 6.18 BPF DSQ-ID build bug, not sched_ext core

### Symptom

`workload_mt` + `detsched2` on `-smp 4` looked nondeterministic on 6.18: two
identical invocations gave different `hash`/`oh`/`ord`, and a minimal 2-thread
racy+yield reproducer differed in ~1/8 runs. The first ~105 logged events matched
and then the order diverged; per-event values stayed identical. The 6.12 build was
deterministic.

### Root cause found with scheduler tracing

The 6.18 BPF build uses `linux-6.18.71/tools/sched_ext/include/scx/...`
(`scx/common.bpf.h`), where DSQ constants are **weak zero-initialised BPF
variables**:

```
const volatile u64 __SCX_DSQ_LOCAL __weak;   /* value filled in by the loader */
#define SCX_DSQ_LOCAL __SCX_DSQ_LOCAL
```

Our minimal loaders (`kernel/a2/src/scxrun.py` on x86, `kernel/arm64/src/scxrun.c`)
do not initialise those variables, so `SCX_DSQ_LOCAL` was **0** in the loaded BPF
program. `detsched2`'s non-target path called
`scx_bpf_dsq_insert(p, SCX_DSQ_LOCAL, ...)`, which became DSQ ID `0`, and the kernel
rejected it immediately with:

```
sched_ext: detschedmt: non-existent DSQ 0x0 for python3[89]
sched_ext: BPF scheduler "detschedmt" disabled (runtime error)
```

The very first non-target task (`python3` / `rcu_preempt`) killed the BPF scheduler,
so `workload_mt` actually ran under ordinary Linux CFS on 4 vCPUs — consequently
timing-dependent and nondeterministic. `detsched2` on 6.12 used the compile-time
`SCX_DSQ_LOCAL` enum from `vmlinux.h`, so it worked there; the "core sched_ext
running-task semantics" theory from the earlier investigation was wrong.

Debug trace evidence (printk at `KERN_EMERG` in `kernel/sched/ext.c` on 6.18.71):
every run showed the `non-existent DSQ 0x0` line, and no `balance_one`/`pick_task_scx`
callbacks ran for the workload threads. The earlier rtest runs had been measuring CFS,
not detsched2.

### Fix

Define the builtin local DSQ ID directly instead of relying on the weak enum
(`SCX_DSQ_FLAG_BUILTIN (1ULL << 63) | SCX_DSQ_LOCAL_ID (2)`,
`9223372036854775810ULL`) for 6.18 builds:

```c
#ifdef DETSIM_SCX_618
#define DETSIM_DSQ_LOCAL 9223372036854775810ULL
#else
#define DETSIM_DSQ_LOCAL SCX_DSQ_LOCAL
#endif
```

Applied to `kernel/a4/src/detsched2.bpf.c` and `kernel/arm64/src/detsched2.bpf.c`
(the arm64 source previously had only the 6.12 kfunc names; it now also takes
`-DDETSIM_SCX_618` with the `scx_bpf_dsq_insert` / `scx_bpf_dsq_move_to_local`
switches and the yield slice-zeroing rule).

### Verification after the fix

| Gate | Result |
|---|---|
| x86 mode 0 (`-smp 4`, seed 1, 168 events) | **10/10** `hash=76181e91e6e627c4 oh=40e34880c88e90a3 ord=ADAAAADAADBBAADAADAAAADAADBBAADA rh=161721410fa57501` |
| x86 mode 2 (`-smp 4`, seed 1, 168 events) | **10/10** `hash=e26f6da95af64123 oh=37788dc3beda20f5 ord=ADAAAAAACAADBBABAAAADAAAABACADBA rh=804094be386dd218` (matches the 6.12/arm64 pin) |
| arm64 HVF mode 0 (`-smp 4`, seed 1) | **3/3** `76181e91e6e627c4 / 40e34880c88e90a3 / ADAAAADAADBBAADAADAAAADAADBBAADA` |
| arm64 HVF mode 2 (`-smp 4`, seed 1) | **3/3** `e26f6da95af64123 / 37788dc3beda20f5 / ADAAAAAACAADBBABAAAADAAAABACADBA` |
| Minimal 2-thread racy+yield reproducer | **10/10 strict alternation** once the scheduler stayed enabled |

The earlier option-1 experiments (`.yield`/`.tick` callbacks, `SCX_SLICE_INF` restore,
non-target DSQ routing, `select_cpu`→0) were re-tested in this light; the yield
slice-zeroing and `SCX_SLICE_INF` pick restore are still kept in `apply_scx_618_patch.cpp`
for the 6.18 scheduler normal path, and the working `detsched2` now runs with the
DSQ-ID fix. No kernel-core workaround is needed for the MT lane.

## 6. Version switch

The 6.12.99 path is untouched and remains the pin in `docs/dependencies.md` and
`docs/spec.md` §3.3. The 6.18 path is opt-in: the updated patch scripts accept both
trees, the BPF sources take `-DDETSIM_SCX_618`, and `apply_scx_618_patch.cpp` is only
run against the 6.18 tree. Nothing in the default build changes until the MT blocker
is resolved.

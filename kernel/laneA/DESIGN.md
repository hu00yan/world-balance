# Lane A — kernel-level deterministic layer (eBPF-first) + algebraic-effect model

Status: design + measured spike (2026-12-31). Route fixed by Tenghu: do not build a
ptrace/LD_PRELOAD shell; make determinism a property of the kernel (eBPF where it works,
kernel source where it must). This document says exactly which is which, with measurements.

## 0. TL;DR

- **eBPF works for the syscall-boundary half of the layer**: two raw-tracepoint programs
  rewrite what userspace sees from `clock_gettime` and `getrandom` (deterministic virtual
  clock / deterministic bytes). Proven: two independent boots produce byte-identical
  deterministic outputs; cost measured (+55 % / +46 % per syscall on a QEMU guest).
- **eBPF cannot do the other half, and we measured why**:
  1. **vDSO** — glibc's `clock_gettime` never enters the kernel. A glibc binary (`busybox date`)
     still reads real time with our eBPF layer active, on all four available clocksources
     (kvm-clock / tsc / hpet / acpi_pm). eBPF has no hook there → **kernel patch required**
     (freeze the vvar/update_vsyscall path onto our virtual clock, or force the vDSO to
     fall back to the syscall).
  2. **fmod_ret / bpf_override_return** only work on functions on the error-injection
     whitelist. On stock Ubuntu 6.8 the whole whitelist is `__do_sys_ni_syscall` (measured:
     `/sys/kernel/debug/error_injection/list`). `ktime_*` / `getrandom` are not on it →
     "fmod_ret to change clock_gettime/getrandom" is **not** available on a stock kernel;
     you add the `ALLOW_ERROR_INJECTION` annotations in kernel source. The syscall-boundary
     rewrite via `bpf_probe_write_user` (what we did) is the eBPF-only substitute.
  3. **interrupts/timers (APIC/HPET), memory ordering, IO completion order, true
     "effect with no side effect"** (skipping the syscall body) → kernel source.
  4. **sched_ext** needs >= 6.12; Ubuntu 6.8 has none (`scx_` symbols absent). On a
     >= 6.12 kernel eBPF *can* own scheduling order (struct_ops sched_ext).
- **egress-a itself cannot host any of this**: the boxd 6.18.0-boxd6 guest kernel is stripped —
  no BTF, no kprobes, no tracefs, no sched_ext, no error injection. All eBPF work ran in a
  stock Ubuntu 6.8.0-163-generic booted under QEMU/KVM on egress-a.

## 1. Measured capability audit

| kernel | BTF | kprobes | tracefs | trampoline | sched_ext | error-inject whitelist |
|---|---|---|---|---|---|---|
| egress-a `6.18.0-boxd6` | no (`/sys/kernel/btf` missing) | no (`register_kprobe`=0) | no (mount: unknown fs type) | symbol only | no | no |
| Ubuntu `6.8.0-163-generic` (QEMU/KVM guest) | yes (`/sys/kernel/btf/vmlinux`) | yes (3 syms) | yes | yes | **no** | only `__do_sys_ni_syscall` |

## 2. What the spike does (kernel-level, eBPF-only)

Files: `src/bpfdet.c` (loader + hand-assembled BPF bytecode, FTLC-compiled, no clang),
`src/init` (initramfs init), `src/build_initrd.sh` (builds initrd + boots the guest).

- Two `BPF_PROG_TYPE_RAW_TRACEPOINT` programs attached to `sys_enter` and `sys_exit`.
  - `sys_enter`: reads `pt_regs` from `args[0]` (via `bpf_probe_read_kernel`), saves the
    user pointer of `clock_gettime` (syscall 228, `regs->si`) and `getrandom`
    (syscall 318, `regs->di`/`regs->si`) into per-map slots.
  - `sys_exit`: reads the syscall number from `regs->orig_ax` (offset 120; `args[1]` is not
    the id for `sys_exit` on 6.8), and
    - clock: `bpf_probe_write_user` writes a deterministic timespec
      (`1700000000 + n/1000` s, `(n%1000)*1e6` ns) into the user buffer;
    - getrandom: writes 16 deterministic bytes derived from counter `n`.
    - counter is an ARRAY map entry; deterministic sequence restarts from 0 every boot.
- The code is raw `struct bpf_insn` emitted by a tiny assembler in C (no clang/libbpf).

Proof (see `results/boot.log`): two independent boots, the 10 deterministic lines
(clock + getrandom after attach) diff **IDENTICAL**:

    vDSO 1700000000.005000000 | SYS 1700000000.006000000
    vDSO 1700000000.007000000 | SYS 1700000000.008000000
    vDSO 1700000000.009000000 | SYS 1700000000.010000000
    getrandom(16): 14cfb7bf000000008adbd33300000000
    getrandom(16): 11cfb7bf000000008bdbd33300000000
    ...

Overhead (1 vCPU QEMU/KVM guest, two globally attached raw tracepoints fire on every
syscall — ~500 000 hits during the run; three boots measured, final boot in
`results/boot.log`):

| op | baseline | with eBPF | delta (3 boots) |
|---|---|---|---|
| `syscall(SYS_clock_gettime)` | 1868.0 cyc/op | 2743.3 cyc/op | **+46 – 55 %** |
| `getrandom(16)` | 2181.9 cyc/op | 3274.0 cyc/op | **+46 – 50 %** |
| FTLC runtime `clock_gettime()` | 1936.0 | 2830.2 | +46 – 48 % |

(A per-syscall kprobe on `__x64_sys_clock_gettime` / `__x64_sys_getrandom` instead of
global raw tracepoints would remove the every-syscall check; still hundreds of cycles
each because of the trap into BPF.)

vDSO measurement: `busybox date` (glibc, uses vDSO) returned real time 1798701204 both
before and after the eBPF layer, and after switching `current_clocksource` to
acpi_pm → hpet → tsc → kvm-clock. Counter delta across the busybox call ≈ 1 (glibc also
does one syscall clock read somewhere, which is intercepted) but its printed time is the
vDSO value. → vDSO has no eBPF hook; kernel patch needed.

## 3. Layered design of the deterministic kernel

| layer | mechanism | status |
|---|---|---|
| L0 time source (clocksource, vDSO/vvar, APIC timer) | **kernel source patch**: virtual clock driven by our tick; `update_vsyscall` writes our time into vvar; vDSO reads it → every libc gets deterministic time | required; eBPF cannot |
| L1 syscall boundary effects (getrandom, clock_gettime syscall path, gettimeofday, nanosleep timeouts, …) | eBPF raw-tracepoint/kprobe rewrite of user-visible results, table-driven responses | **working, measured** |
| L2 scheduling / wakeup order | sched_ext struct_ops on >= 6.12, or small scheduler patch for deterministic run queue + no timer preemption | eBPF possible on 6.12+; 6.8 needs patch |
| L3 interrupt/IO/network timing | kernel source (tick, irq injection, block layer) | out of eBPF's reach |
| L4 fault injection | effect response table (L1) + synthetic timer/irq events from L2/L3 | via handler |
| L5 snapshot/fork/rollback | whole-state capture: VM snapshot (lane B synergy) or task-state snapshot; effect log | next milestone |
| L6 memory model (atomics, ordering) | hardware/kernel semantics; do not try to "overwrite" — prove determinism by single-CPU/serialized execution instead | stated, not attempted |

"True effect without side effect": L1 as measured rewrites results *after* the syscall has
run (getrandom still consumed the kernel RNG; the caller just never sees it). Making the
effect *not happen* needs the kernel to dispatch the syscall to the handler instead of the
real implementation — a small patch to the syscall dispatch (check an effect table first)
or seccomp-style interception. Recorded as required kernel work, not eBPF work.

## 4. Algebraic-effect model on this layer

Model: **every external interaction is an effect operation**; a handler owns all of them.

```
effect Time.now / Time.sleep | Rand.bytes | Net.send/recv | IO.read/write |
       Sched.switch / Sched.wake | Signal.raise | Clock.tick
```

Handler response is one of: **Value** (answer now), **Suspend** (park), **Fork** (clone),
**Rollback** (discard suffix). Handler state = effect table keyed by (task, effect seq);
a seed selects the table; a trace is just the table's realized prefix.

Where the continuation lives in this design:
- Every effect is trapped at a **kernel boundary**: syscall entry/exit (L1, eBPF) or the
  scheduler/timer points (L2/L3, patched kernel). The continuation of an effect is the
  *trapped task itself*: its pt_regs + address space + kernel objects. Because the trap is
  synchronous and the task is parked in the kernel, **no language/runtime support is
  needed** to capture it: stopping the task = capturing the continuation.
- Suspend = task parked at the boundary; the handler (a userspace controller writing the
  effect table / a BPF map) decides when to resume it.
- Fork = duplicate the continuation: `fork()` of the parked task (COW mm) or a VM snapshot
  (lane B) → the two copies continue from the same effect point with independent tables.
- Rollback = resume an earlier snapshot and *truncate* the effect table after that point
  (the handler just discards the responses the rolled-back timeline consumed).
  Snapshot = base state + the position in the effect table = "state + pending effect".
- Thread scheduling is an effect too: when the scheduler is ours (sched_ext / patch), a
  thread's next run point is an effect boundary, so suspend/fork/rollback works for
  multi-threaded programs as well. Without owning the scheduler you only capture at
  syscall boundaries (still enough for one thread at a time).
- Optional runtime cooperation: a tiny shim could turn *local* async work (epoll events,
  signal delivery) into explicit effect points; not required for correctness, just a
  perf/precision win.

Irreversible / external-world effects (the honest part):
- **Quarantine (default)**: network I/O is answered from the handler's model (never
  actually sent); disk writes go to an overlay/snapshot whose changes can be discarded;
  this makes them ordinary reversible effects. (Matches Antithesis' own "external
  dependencies must be mocked".)
- **Commit fence**: some effects are truly outside our control (a real HTTP POST, an
  email, a payment). Those cannot be rolled back. Rule: a snapshot point may only be
  taken before an irreversible effect is *committed*; once committed, the effect carries
  an idempotency key and the rollback point moves to after the commit. The handler
  classifies every effect as `reversible | commit | external`; a Rollback that would
  cross a `commit` is refused (or the effect is re-served from the table with the same
  idempotency key, i.e. "at-most-once" semantics).
- **Consequence**: a program that must be forkable cannot be allowed to do real external
  writes before its snapshot points; the effect handler enforces this by construction
  (everything is answered by the handler, so the only way out is a declared commit).

## 5. Milestones (in order, per the steer)

1. **Clock + random at kernel level, proven** — done in spike for the syscall path
   (measured determinism + overhead). Next fix: vDSO + clocksource kernel patch → all
   clock reads deterministic for glibc binaries too.
2. **Deterministic scheduling** — get a >= 6.12 kernel (sched_ext) or write the scheduler
   patch; enforce a single deterministic runnable order and eliminate timer preemption
   except via the handler.
3. **Snapshot/restore** — fork-based continuation duplication at an effect boundary
   (syscall stop) first, VM-level snapshot (lane B) for full kernel state; effect table
   versioning for rollback.
4. **Fault injection + handler API** — effect table as the single API: network
   delay/drop, clock jump, disk errno are just handler answers.

## 6. What eBPF can / cannot do (one table)

| capability | eBPF | kernel source |
|---|---|---|
| rewrite syscall-visible clock/random results | **yes** (measured, +46–55 %/call) | — |
| skip the syscall body (true effect) | no | yes (dispatch patch) |
| vDSO clock reads | no (measured) | yes (vvar/update_vsyscall) |
| fmod_ret on ktime_*/getrandom | no — whitelist only `__do_sys_ni_syscall` | yes (annotate ALLOW_ERROR_INJECTION) |
| timer tick / APIC interrupt injection | no | yes |
| memory ordering / atomics | no | hardware / serialised execution |
| scheduling order | yes if >= 6.12 (sched_ext) else no | yes |
| IO completion order, block layer | no | yes |
| observe events / emit effect responses | yes | — |
| snapshot/restore | no | yes (+ VM snapshot) |

## Round 2 — kernel half executed on Linux 6.12.99 (patched, QEMU/KVM on egress-a)

Kernel built from linux-6.12.99 (gcc 13.3, kernel's own build system — FTLC cannot build a
Linux kernel: freestanding, no libc/Fil-C runtime; this is upstream kernel source, not our
project code). Config: DEBUG_INFO_BTF, SCHED_CLASS_EXT, FUNCTION_ERROR_INJECTION, KPROBES,
BPF_SYSCALL/JIT, FTRACE, DEBUG_FS.

### Step 1 — vDSO routed to the virtual clock (patch + measured)
Patches (src/apply_patches.cpp):
- `arch/x86/include/asm/vdso/gettimeofday.h`: `arch_vdso_clocksource_ok()` returns `false`
  → do_hres returns -1 → `__cvdso_clock_gettime`/`gettimeofday` take
  `clock_gettime_fallback` (raw syscall). This is the switch the clocksource alone could
  never throw (x86 hard-coded `return true`).
- `arch/x86/entry/vdso/vclock_gettime.c`: `__vdso_time()` now calls
  `clock_gettime_fallback(CLOCK_REALTIME)` instead of reading vvar.

Before (Ubuntu 6.8, unpatched): busybox `date` (glibc) read real time with the eBPF layer
attached, on all four clocksources.
After (6.12.99 patched + bpfdet attached): busybox `date` = `1700000000` on kvm-clock,
acpi_pm, hpet and tsc; two independent boots diff IDENTICAL (det2-two-boot.txt).
Cost measured with eBPF attached on 6.12: syscall clock_gettime 1652→2449 cyc/op (+48 %),
clock_gettime() (now through syscall) 1730→2479 (+43 %), getrandom 1970→2899 (+47 %).
Side effect: every glibc clock read is now a syscall until the layer is attached (the price
of making it interceptable); later replace with a vvar freezegate if the syscall cost matters.

### Step 2 — ALLOW_ERROR_INJECTION + fmod_ret trampoline (no probe_write_user)
Patch: `kernel/time/timekeeping.c` — `ALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO)`
(added <linux/error-injection.h>). Kernel-side whitelist symbol verified in vmlinux:
`_eil_addr_ktime_get_real_seconds`.
Loader src/bpfmodret.c: parses /sys/kernel/btf/vmlinux (own BTF walker) → BTF id of
`ktime_get_real_seconds` = 110397, loads BPF_PROG_TYPE_TRACING with
expected_attach_type=BPF_MODIFY_RETURN (26), attach_btf_id=110397, links via BPF_LINK_CREATE
(attach_type 26).

Measured: before syscall(SYS_time)=17987026xx (real); after attach = 1700000001,
1700000003, 1700000005 (deterministic counter). Two boots identical.
Honest limit: fmod_ret can override scalar returns only. `getrandom` has no scalar-return
function in its path (get_random_bytes_user fills the user buffer via copy_to_iter), so
getrandom determinism still uses the syscall-boundary rewrite (probe_write_user) or would
need a kernel-side virtual RNG source.

### Step 3 — sched_ext minimal FIFO: NOT done (blocker named)
6.12.99 has CONFIG_SCHED_CLASS_EXT=y, but a scheduling policy must be registered through
BPF struct_ops: BPF_MAP_TYPE_STRUCT_OPS(26) + BPF_PROG_TYPE_STRUCT_OPS programs keyed by
the BTF ids of the sched_ext_ops members, and `scx_ops_enable()` (kernel/sched/ext.c:5522)
is only reached from the bpf_struct_ops map registration path. Writing that raw
struct_ops loader without clang/libbpf (FTLC-only rule) needs: BTF member-offset walking
of `struct sched_ext_ops` (kernel/sched/ext.c:205), func-proto BTF ids for attach_btf_id,
kfunc call encoding (BPF_PSEUDO_KFUNC_CALL with btf ids of scx_bpf_dispatch /
scx_bpf_consume, ext.c:6284), and the struct_ops map value blob of prog fds. Not attempted.
The deterministic-scheduling step is open.

## Round 3 — minimal sched_ext FIFO scheduler (clang-18/libbpf research allowance)

Built and ran on the patched 6.12.99 guest:
- `src/fifo.bpf.c` (clang-18, target bpf, vmlinux.h generated by bpftool from our vmlinux):
  `sched_ext_ops detsim_fifo_ops = { .name="detsim_fifo", .enqueue=..., .dispatch=... }`
  - `enqueue(p, enq_flags)`: records p->pid into an array map `enq_seq` (FIFO of runnable
    order), then `scx_bpf_dispatch(p, SCX_DSQ_GLOBAL, SCX_SLICE_DFL, enq_flags)`.
  - `dispatch(cpu, prev)`: `scx_bpf_consume(SCX_DSQ_GLOBAL)`.
- `src/scxload.c` (libbpf: bpf_object__open_file/load → bpf_map__attach_struct_ops): attaches,
  optionally runs a command under the scheduler, dumps `enq_seq`/count, detaches.

Observed (boot-6.12-scx.log is identical to results/boot-6.12-patched.log, tail):
`sched_ext: BPF scheduler "detsim_fifo" enabled` → busybox date works → cmd exits 0 →
`enqueue count = 6 / first 6 enqueued pids: 18 79 18 82 18 79` → disabled cleanly.
So wakeup/enqueue order is fully visible and controlled by our enqueue order in the FIFO DSQ.
Side effect: single CPU-bound workload 59.1M → 53.2M cycles (no measurable overhead; same
workload single task); syscalls/busybox run normally under the scheduler.

### Migrating this to FTLC (what is needed)
What used clang/libbpf: (1) compiling fifo.bpf.c → BPF ELF object (BTF + relocations),
(2) libbpf's struct_ops attach.
1. BPF object: FTLC cannot emit BPF bytecode (no bpf target). Two FTLC-native routes:
   a. Raw bpf() syscalls + hand-written BPF insns (as in src/bpfdet.c / bpfmodret.c):
      needs (i) BTF walker for `struct sched_ext_ops` member offsets + size (our
      bpfmodret.c BTF walker already parses the format; add STRUCT member walking),
      (ii) func-proto BTF ids for the members we implement (attach_btf_id per
      BPF_PROG_TYPE_STRUCT_OPS prog), (iii) kfunc call encoding BPF_PSEUDO_KFUNC_CALL with
      the BTF id of `scx_bpf_dispatch`/`scx_bpf_consume` (resolved via vmlinux BTF),
      (iv) BPF_MAP_TYPE_STRUCT_OPS map_create (btf_fd via BPF_BTF_GET_FD_BY_ID id=1,
      btf_vmlinux_value_type_id = struct sched_ext_ops id, value_size from BTF) and
      MAP_UPDATE with the value blob holding u32 prog fds in the pointer slots.
   b. Or a tiny BPF assembler in FTLC-C (same pattern as bpfdet.c) generating the two
      programs.
2. Loader: replace libbpf calls with the raw bpf syscalls above (FTLC-compiled, no libbpf).
   Estimated ~300–400 lines total. All our other tools are already FTLC-built.

## Round 4 (E2) — FTLC-only struct_ops loader: DONE, same detsim_fifo loaded with raw bpf()

`src/scxraw.c` (FTLC-compiled, no clang/libbpf/BPF ELF, ~500 lines) replaces both
`fifo.bpf.c` → clang and `scxload.c` → libbpf. It attaches the same FIFO scheduler on the
patched 6.12.99 guest from an initrd that contains **no libbpf, no libelf, no fifo.bpf.o**
(only busybox + this static FTLC binary + cpubench). Proven in
`results/boot-e2-scxraw.log`:

    btf: sched_ext_ops id=117555 size=424 vlen=39 kflag=0
    btf: member name idx=38 off=296 | enqueue idx=1 off=8 | dispatch idx=3 off=24
    btf: sched_ext_ops.data in value type: struct id=117640 size=512 data_off=64
    btf: task_struct.pid off=1600
    btf: kfunc scx_bpf_dispatch=129070 scx_bpf_consume=129058
    progs: enqueue fd=5 (34 insns), dispatch fd=6 (4 insns)
    struct_ops map fd=8 value_size=512
    sched_ext: BPF scheduler "detsim_fifo" enabled
    SCX detsim_fifo attached (raw bpf, no libbpf)
    Thu Dec 31 08:23:14 UTC 2026           <- busybox date ran under the scheduler
    cmd exited 0 / enqueue count = 7 / first 7 enqueued pids: 18 61 18 64 18 61 18
    sched_ext: BPF scheduler "detsim_fifo" disabled (unregistered from user space)

Same shape as the clang/libbpf run (18 79 18 82 18 79 18): FIFO enqueue/consume order is
recorded and the scheduler detaches cleanly. cpubench under it: 54.9M / 54.55M vs 54.2M
baseline (noise; same as lane A round 3).

What the raw load actually requires (all verified against the 6.12.99 source):
- **BTF walk** of `/sys/kernel/btf/vmlinux`: struct `sched_ext_ops` (id, size, member
  indices & byte offsets for `name`/`enqueue`/`dispatch`), struct
  `bpf_struct_ops_sched_ext_ops` (the *map value type*; id=117640, size=512, `data` at
  offset 64 — it wraps `bpf_struct_ops_common_value` + cacheline-aligned sched_ext_ops),
  `task_struct.pid`, and BTF_KIND_FUNC ids of `scx_bpf_dispatch`/`scx_bpf_consume`.
- **struct_ops programs**: `BPF_PROG_TYPE_STRUCT_OPS` (27), `attach_btf_id` = BTF id of
  `struct sched_ext_ops` (117555), `expected_attach_type` = **member index** of the op
  (enqueue=1, dispatch=3) — not the func_proto id, the kernel checks both against the
  member (verifier.c:22167, bpf_struct_ops.c:761-770). License "GPL".
- **BPF ABI for struct_ops programs**: the compiled entry receives r1 = pointer to the
  argument frame (`ctx[0]` = first arg, `ctx[1]` = second; clang's BPF_PROG wrapper does
  the same, verifier `btf_ctx_access` resolves so ctx offsets map to args). Hence
  `p = *(u64*)(r1+0)`, `enq_flags = *(u64*)(r1+8)`.
- **kfunc calls**: 1 insn `code=0x85, src_reg=BPF_PSEUDO_KFUNC_CALL(2), imm=btf_id_func`
  (verifier.c:3063 / libbpf.c:6135). `SCX_DSQ_GLOBAL = 0x8000000000000001`,
  `SCX_SLICE_DFL = 20000000`.
- **STRUCT_OPS map** (`BPF_MAP_TYPE_STRUCT_OPS` = 26): key_size=4, max_entries=1,
  value_size = BTF size of `bpf_struct_ops_sched_ext_ops` (512), `map_flags=0` (no
  BPF_F_LINK → registration happens in MAP_UPDATE_ELEM itself, unregistration on
  MAP_DELETE_ELEM), `btf_vmlinux_value_type_id` = 117640. **Gotcha**: map_create also
  requires a *non-kernel* `btf_fd` (syscall.c:1379-1396 → EACCES if you pass the vmlinux
  BTF fd), so the loader BTF_LOADs a 45-byte user BTF blob (one INT type) and passes that
  fd.
- **Value blob**: zeroed `bpf_struct_ops_sched_ext_ops`; at `data_off + member_off`:
  ASCII "detsim_fifo" in `name`, and the u32 prog fds in the `enqueue`/`dispatch` pointer
  slots (kernel reads `*(unsigned long*)(udata+moff)`).
- **Hand-assembled insns** (2 maps, 34 insns enqueue, 4 insns dispatch): `map_lookup_elem`
  (helper 1), `map_update_elem` (helper 2), `BPF_STX` (not `BPF_ST`!) for stack stores of
  register values, `BPF_PSEUDO_MAP_FD` ldimm64 for map refs. Both programs passed the
  verifier on the first try once the kfunc/layout was right; the one runtime bug was
  BPF_ST storing the immediate 0 instead of the register (enq_seq was all zeros until
  fixed).

Repro: `~/ftlc -O2 -o scxraw scxraw.c; ./build_e2.sh` in `/home/boxd/detsimE2` on egress-a
(kernel: `/home/boxd/detsimA/linux-6.12.99/arch/x86/boot/bzImage`).

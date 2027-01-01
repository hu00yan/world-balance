# eBPFOS 7.1.8 `copy_table+0x8f` crash — five-level paging bug in `ptview.c`, `no5lvl` workaround + patch

Measured on egress-b (2026-12-31 → 2027-01-01) against the eBPFOS 7.1.8 release bundle
(`~/.local/share/ebpfos/bundle`) + source checkout `~/ebpfos` @7059abd + kernel
`~/ebpfos-linux` (`ebpfos/v7.1.8` @342807e).

## Root cause

The crash is a **five-level-paging (LA57) bug in the eBPFOS kernel's private page-table
view** (`kernel/ebpfos/ptview.c`, `map_page`), not anything about per-netns views, catalog
member count, or AOT/native images.

- The host CPU (AMD EPYC, QEMU `-cpu host`) exposes `la57`; the bundle kernel is built
  with `CONFIG_PGTABLE_LEVELS=5` and **boots in 5-level paging** (CR4 has the LA57 bit
  set; Oops stacks/direct-map addresses are in the `ff11…` L5 physmap window; `PGD … P4D 0`
  in the Oops; `/proc/cmdline` has no `no5lvl`).
- `map_page()` walks fixed **four** levels after the root slot (pgd → pud → pmd → pte). On
  a 5-level kernel the root slot points to a **P4D** table; indexing it as a PUD selects a
  bogus entry, the following levels copy a wrong table and `copy_table(binding,
  (void *)pmd_page_vaddr(*pmd), true)` gets a garbage source pointer
  (e.g. `ff11e3fef000f000`), page-faulting at `copy_table+0x8f`.
- Proof from the shipped AOT image: `.__bpf_native_ebpfos_ptview_bind_1_1` at
  `0xffffffff81585a24`; the Oops' return address (+0x2bd) is the third `copy_table` call,
  fed by `pmd_page_vaddr(*pmd)` with fixed 4-level `>>27`/`>>18` shifts.
- The repo itself documents the limit: `runtime/link/ptview.md` ("four-level paging …
  five-level paging … later work"), KVM tests launch QEMU with `-cpu host,pcid=off,la57=off`,
  and `configs/aot-isolation.config` sets `CONFIG_X86_5LEVEL=n`. The release bundle boots
  5-level on any la57 host, so every task-scoped view that patches a **kernel text page**
  (sched_class replacement, apache-fastpath, redis-get) crashes.
- Syscall-entry components (deterministic clock / getrandom / sleep / yield) are unaffected:
  they only swap `sys_call_table` pointers and never bind a text page view.
- Independent of `--image aot` vs `--image native`, of scope (pid/cgroup/netns), and of the
  number of catalog members.

## Workaround (no rebuild) and real fix

1. **Immediate:** boot the guest with the kernel command-line parameter **`no5lvl`**
   (or `-cpu host,la57=off`, which is what the eBPFOS repo's own tests do).
   `EBPFOS_KERNEL_ARGS=no5lvl` in the guest wrapper is enough.
2. **Source patch:** [`kernel/ebpfos/ptview-5level.patch`](../kernel/ebpfos/ptview-5level.patch)
   (unified diff against `kernel/ebpfos/ptview.c` @342807e; same file as
   `handoffs/detsim/FIX/ptview-5level.patch`). It adds the P4D level to `map_page()` when
   `pgtable_l5_enabled()`, (re)allocates/copies the P4D table like the other levels, and
   rejects `!p4d_present` / `!pud_present` / `pud_leaf` / `!pmd_present` / `pmd_leaf` with
   `-EINVAL` instead of calling `copy_table` on a non-table entry.

Validated end to end on egress-b: the patched kernel boots **in 5-level mode**
(`max_arch_pfn = 0x10000000000`, `la57` in cpuinfo, no `no5lvl`) and both the minimal
`function:select_task_rq_fair` repro and `examples/apache-fastpath` succeed.

## Before / after

| test (same bundle, same host) | before (default, 5-level) | after |
|---|---|---|
| minimal `function:select_task_rq_fair` (cgroup) | guest Oops `RIP copy_table+0x8f`, `PGD … P4D 0`, vm incomplete | `no5lvl`: publish rc 0, rollback rc 0; patched 5-level kernel: publish rc 0 |
| `examples/redis-get` | crash (`copy_table+0x8f`, aot/native, cgroup/global) | `no5lvl`: publish ok (linked 2 / restored 2), first two GETs 2→0 redis calls, `binary_integrity: true`, rollback restores 2→4 |
| `examples/apache-fastpath` | crash at publish time | `no5lvl`: native 20,485 → component 361,984 serv/s = **17.67×**, p99 6.61 → 0.141 ms, 10,895,677 req, fast_path_hits 10,895,701 (≈1.0), byte-identical to Apache oracle, linked 2 / restored 2 |
| same, patched 5-level kernel (no boot arg) | — | native 22,621 → component 392,651 serv/s = **17.36×**, p99 5.75 → 0.116 ms, 11,818,815 req, fast_path_hits 11,818,837, linked 2 / restored 2 |

This unblocks the 10× HTTP arm that SPEED10 had recorded as "unmeasurable (release bug)".

## Reproduce (egress-b)

```sh
# minimal repro: guest crashes within ~25 s (serial: Oops copy_table+0x8f)
python3 vmwrap.py --bundle $BUNDLE vm --current-cli --image aot --out /tmp/fix-min-crash --command 'python3 run.py'
# workaround:
EBPFOS_KERNEL_ARGS=no5lvl python3 vmwrap.py --bundle $BUNDLE vm --current-cli --image aot \
  --out /tmp/fix-min-no5lvl --command 'python3 run.py'      # publish rc 0, rollback rc 0
```

Files from the investigation: `handoffs/detsim/FIX/repro/` (minimal component + wrapper),
`handoffs/detsim/FIX/results/` (Oops serial, apache/redis results on both arms).

## Reproduce from this repo

`kernel/ebpfos/verify.sh` is the reproducible entry point: it fetches the pinned eBPFOS CLI
(`eunomia-bpf/ebpfos` @ `7059abd`), downloads the public v0.1.0 release bundle (1.6 GB,
sha256-checked in `kernel/ebpfos/expected/bundle.sha256`), builds the minimal
`function:select_task_rq_fair` component, and checks the expected Oops (`copy_table+0x8f`)
and the `no5lvl` publish rc 0. `verify.sh --with-patched-kernel` additionally fetches
`eunomia-bpf/ebpfos-linux` @ `342807e`, applies `kernel/ebpfos/ptview-5level.patch`, builds
a 5-level kernel with `LLVM=-18` and checks that it publishes with `max_arch_pfn =
0x10000000000`. Requirements and file map: `kernel/ebpfos/README.md`.

## Patched-kernel arms: sched_class + apache + redis (hash-pinned)

All below use the patched 5-level `bzImage` sha256
`6a87402b1acc88cce962c0815825b4d0bb6605ba5c98bc2b1192975ed629cbff`
(kernel @342807e + `ptview-5level.patch` sha256 `5eec62fa…c395d7ca`, `LLVM=-18`,
rung 04-isolation + `CONFIG_X86_5LEVEL=y`, boots with `max_arch_pfn = 0x10000000000`)
and the public v0.1.0 bundle (`aot.bzImage` `cfc58846…`, `rootfs.tar.gz` `e4ff415a…`).

- **sched_class replacement** (`function:select_task_rq_fair`): publishes and rolls back
  with rc 0. Pipe-wakeup placement probe (3 trials × 8 children woken by the in-scope
  parent): replacement returning CPU 2 lands **17/24** wakes on CPU 2 vs **7/24** baseline
  and **5/24** after rollback; returning 0 gives 14/24 on CPU 0 vs 7/24 baseline
  (`kernel/ebpfos/expected/sched-wake-return{2,0}.json`). Deterministic placement works
  on the patched kernel.
- **apache-fastpath**: 22,621 → 392,651 serv/s (**17.36×**), p99 5.75 → 0.116 ms,
  11,818,815 requests, fast_path_hits 11,818,837, byte-identical responses
  (`kernel/ebpfos/expected/apache-patched-5level-result.json`).
- **redis-get**: linked 2 / restored 2, errors 0; first two GETs 2→0 redis calls, peer 2,
  binary integrity true; pipelined GET bench selected 597–605k vs peer 516–556k req/s
  (1.07–1.17×, Python client bound — the functional kernel fastpath result, not the
  author's 2.5× benchmark) (`kernel/ebpfos/expected/redis-get-patched-5level.json`).

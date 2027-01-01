# eBPFOS 7.1.8 — `copy_table+0x8f` (LA57 / 5-level paging) fix, reproducible kit

This directory makes the eBPFOS 7.1.8 crash investigation independently reproducible.
It contains the minimal repro component, the scripts that fetch the public release bundle
and CLI at pinned revisions, the kernel patch, and the expected outputs. Nothing large
(no bundle, no image) is committed; the scripts fetch what is pinned below.

| file | role |
|---|---|
| `verify.sh` | one entry point: builds the minimal component, runs (1) unpatched bundle (expects `copy_table+0x8f` Oops), (2) `EBPFOS_KERNEL_ARGS=no5lvl` workaround (expects publish rc 0), (3) optional patched 5-level kernel |
| `setup.sh` | pins `eunomia-bpf/ebpfos` @ `7059abd`, builds its venv, fetches release v0.1.0 bundle (`ebpfos --bundle ... fetch`, 1.6 GB) and checks `expected/bundle.sha256` |
| `build-patched-kernel.sh` | fetches `eunomia-bpf/ebpfos-linux` @ `342807e`, applies `ptview-5level.patch`, configures rung `04-isolation` + `CONFIG_X86_5LEVEL=y` + BTF, builds `bzImage` with `LLVM=-18` |
| `ptview-5level.patch` | the kernel fix (P4D level in `map_page()`, reject non-present/huge leaves) |
| `repro/` | `sched.c` (no-op `function:select_task_rq_fair`), `cat_sched.json`, guest driver `run.py` |
| `expected/` | crash serial excerpt, result JSONs for the apache fastpath arms on `no5lvl` and patched 5-level kernel, bundle sha256 list, build/paging probe output |

## Requirements

- x86-64 Linux host with `/dev/kvm`, QEMU, `cpio`, `cc` (eBPFOS quick-start requirements).
- `git`, `python3` >= 3.12 with venv; network access to GitHub (bundle download is 1.6 GB).
- For the bundle arms: none of LLVM/clang is needed; the bundle carries its own compiler.
- For `--with-patched-kernel`: `clang-18`, `lld-18`, `make`, `flex`, `bison`, `bc`,
  `libelf-dev` (`/usr/include/gelf.h`), `dwarves` (`pahole`), and ~8 GB free disk.
  `sudo apt-get install -y libelf-dev dwarves` on Ubuntu 24.04.

## Run

```sh
cd kernel/ebpfos
./verify.sh                                      # bundle arms only (~2 min)
./verify.sh --with-patched-kernel                # + kernel build (~10 min) and 3rd arm
```

What it does:

1. `setup.sh` (on demand): clones the eBPFOS CLI at `7059abd`, fetches the v0.1.0 bundle from
   `https://github.com/eunomia-bpf/ebpfos/releases/download/v0.1.0/ebpfos-x86_64.tar.gz`,
   and verifies the sha256 of every extracted asset (`expected/bundle.sha256`).
2. Builds `sched.component` (`function:select_task_rq_fair`) on the host.
3. Boots the guest with `--image aot` and runs `repro/run.py`. On a host whose CPU exposes
   `la57` (the guest uses `-cpu host`), the unpatched bundle crashes at publish with
   `RIP: 0010:copy_table+0x8f/0xe0` (`PGD ... P4D 0`) — expected, arm passes on that match.
   Hosts without `la57` skip this arm (it cannot reproduce there).
4. Boots again with `EBPFOS_KERNEL_ARGS=no5lvl`: publish rc 0, rollback rc 0.
5. Boots `no5lvl` a second time and compares the normalized stdout (publication id masked):
   both boots must print the same `RESULT_JSON` observations and the same bytes.
6. With `--with-patched-kernel`: builds the patched kernel, boots it with the default `-cpu
   host` (no `no5lvl`), expects publish rc 0 and `max_arch_pfn = 0x10000000000` (5-level
   mode confirmed).

Exit code is 0 only when every executed arm matches.

## Why the crash happens (short)

`kernel/ebpfos/ptview.c:map_page()` walks four levels after the root slot (`pgd → pud →
pmd → pte`, "folded p4d"). On a 5-level kernel (LA57 active, which the shipped bundle takes
by default on la57 hosts), the root slot is a P4D table; the wrong index is followed and the
third `copy_table(binding, pmd_page_vaddr(*pmd), true)` reads a garbage source pointer.
Full analysis: [`../../docs/ebpfos-5level.md`](../../docs/ebpfos-5level.md).

## Measured results (egress-b, same bundle)

| arm | result |
|---|---|
| unpatched, default (5-level) | guest Oops `copy_table+0x8f` at publish; no numbers (this blocked SPEED10's HTTP/Redis arms) |
| apache-fastpath, `no5lvl` | native 20,485 → component 361,984 rps **(17.67×)**, p99 6.61 → 0.141 ms, byte-identical |
| apache-fastpath, patched 5-level kernel | native 22,621 → component 392,651 rps **(17.36×)**, p99 5.75 → 0.116 ms |
| redis-get, `no5lvl` | publish ok (linked 2 / restored 2), first two GETs 2→0 redis calls, rollback restores |
| minimal `select_task_rq_fair` | crash before; publish rc 0 with `no5lvl` or patched kernel |

The apache/redis examples are run from the eBPFOS checkout (`examples/redis-get`,
`examples/apache-fastpath`; the apache payload is staged by the example's `stage.sh` from
Ubuntu packages + wrk). Their result JSONs are kept in `expected/`.

## What is not in the repo

- The 1.6 GB release bundle and its images (`aot.bzImage`, `native.bzImage`, `rootfs.tar.gz`,
  `catalog.json.gz`, ...): fetched by `setup.sh` from the public eBPFOS v0.1.0 release and
  checked against `expected/bundle.sha256`.
- The eBPFOS CLI and kernel source: pinned revisions above, fetched by the scripts.
- The staged Apache/wrk payload: rebuilt by `examples/apache-fastpath/stage.sh` (needs
  apt-get download and network).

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
| `repro/` | `sched.c` (no-op `function:select_task_rq_fair`), `cat_sched.json`, guest driver `run.cpp` |
| `expected/` | crash serial excerpt, result JSONs for the apache fastpath arms on `no5lvl` and patched 5-level kernel, bundle sha256 list, build/paging probe output |

## Requirements

- x86-64 Linux host with `/dev/kvm`, QEMU, `cpio`, `cc` (eBPFOS quick-start requirements).
- `git`, `seed/bin/seed_twin` >= 3.12 with venv; network access to GitHub (bundle download is 1.6 GB).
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
3. Boots the guest with `--image aot` and runs `repro/run.cpp`. On a host whose CPU exposes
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
| sched_class replacement on patched 5-level kernel | component returning CPU 2: in-scope pipe-wakeups land on CPU 2 for **17/24** children vs **7/24** baseline and **5/24** after rollback; returning 0 gives CPU 0 for 14/24 vs 7/24 baseline (`expected/sched-wake-return2.json`, `expected/sched-wake-return0.json`) |
| redis-get on patched 5-level kernel | publish ok (linked 2 / restored 2, errors 0), first two GETs 2→0 redis calls, peer 2, binary integrity true; pipelined client bench (selected vs peer server): 597–605k vs 516–556k req/s = 1.07–1.17× (`expected/redis-get-patched-5level.json`) |

### Hashes for the patched-kernel runs

- patched 5-level `bzImage`: `6a87402b1acc88cce962c0815825b4d0bb6605ba5c98bc2b1192975ed629cbff`
  (`/home/boxd/kbuild-fix/arch/x86/boot/bzImage`, built from kernel @342807e + patch, `LLVM=-18`, rung 04-isolation + `CONFIG_X86_5LEVEL=y`, BTF)
- `ptview-5level.patch`: `5eec62fa695c990d9559a9aa6f15acc2f024fb05375cc8c475fed945c395d7ca`
- release bundle: `aot.bzImage` `cfc588469e4bbaa0a2e7fb76ade26b72fa90eb4a927adb1566a262aa1dc09b8d`,
  `rootfs.tar.gz` `e4ff415aecf633b587b100eebc6925a3725c5f778ff9ad2a267cb6a6e5bacae7`,
  `manifest.json` `d2a8fe249a0dd7dc7811c1c08b6c1af4d2d65eaa158d583de7da9c70ce3ebb34`
- repo commit with this kit: see `git log -- kernel/ebpfos` (initial kit `e5552bf`)

Extra repro scripts: `repro/sched-wake.cpp` (pipe-wakeup CPU placement probe),
`repro/sched_cpu2.c` (returns CPU 2), `repro/redis-bench.cpp` (redis-get example plus a
pipelined GET benchmark in the published child).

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

C++ port check (2027-01-01, egress-b, with `/home/boxd/ebpfos-kit` and KVM via sudo):
`repro/run.cpp` built by FTLC replaces the Python guest driver and `verify.sh` reports
`PASS: guest Oops copy_table+0x8f`, `PASS: publish rc 0, RESULT_JSON present`,
`PASS: two boots normalized output identical` → `ALL PASS`. `repro/sched-wake.cpp` and
`repro/redis-bench.cpp` compile with FTLC (`make port-check`); the eBPFOS `sched.component`
workloads themselves were not re-timed after the port.

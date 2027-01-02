# External dependencies — inventory, ownership, takeover plan, kernel upgrade playbook

Status 2027-01-01, `main` `88b164e`. This is the answer to Tenghu's question (2027-01-01):
eBPFOS is a dependency — *what else does world-balance lean on, and if upstream stops
updating, how do we own it ourselves?*

Nothing here is vendored today except what is committed under `kernel/`, `qemu/`,
`shared/` and `formal/`. Sources, pins and requirements are the ones written in
`docs/spec.md`, `docs/acceptance-v1.0.md`, `kernel/ebpfos/README.md`, `qemu/README.md`,
`formal/README.md` and `README.md`; file/line references below point at the evidence.

## 0. How to read this

- **Tier 0 (own it now)** — the build or the determinism claim breaks without it.
  A stop of upstream work is a stop of ours. Everything in this tier is either already
  pinned by sha256 in-repo or should be.
- **Tier 1 (needed for a specific lane)** — the kernel lane, the eBPFOS lane, the QEMU
  snapshot lane, the proof gate, the cluster/raft demo. A stop costs that lane, not the
  product.
- **Tier 2 (test subjects)** — real upstream binaries we run *as workloads* in the app
  pilots (`docs/apps/*`). If one dies we swap it; we never take it over.

For each dependency: what we use it for · version pinned · patches we carry · upstream
owner · last activity / abandonment risk · takeover route if upstream stops.

## 1. Summary

| Dependency | Tier | Pinned to | Our patches | Owner upstream | Abandonment risk | Takeover route | Effort |
|---|---|---|---|---|---|---|---|
| **FTLC** (Fil-C) | 0 | 0.4.22 / 0.5.9 (a64) / 0.5.11 / 0.6.1 — floating | none | Filip Pizlo (rysana.com) | **high volatility** (releases several/day, auto-updates on the Mac, no `-shared`) | pin + mirror the release binaries by sha256; source fork `pizlonator/fil-c` | hours to pin, days to fork |
| **Linux 6.12.99** + patch set | 0 | tarball sha256 `6a477222…408629`; **candidate 6.18.71** `d11c8114…4896536` (MT green x86+arm64, see `docs/kernel-upgrade-6.18.md`) | patch scripts + Kconfig | kernel.org LTS (G. Kroah-Hartman) | 6.12 LTS window ends ≈ now; kernel is LTS so never "abandoned" | we already own the patch set; vendor tarball/mirror | low (LTS available) |
| **eBPFOS 7.1.8** + bundle + fork | 1 | CLI `eunomia-bpf/ebpfos` @`7059abd`, kernel `eunomia-bpf/ebpfos-linux` @`342807e` (`ebpfos/v7.1.8`), bundle v0.1.0 sha256-listed (1.6 GB) | `kernel/ebpfos/ptview-5level.patch` | eunomia-bpf org (main dev `yunwei37`) | **high** — pre-1.0, one maintainer, submodule pins move weekly | fork both repos + mirror bundle; or drop the component lane | 3–8 days to fork+rebuild |
| **QEMU 8.2.2** + 2 patches | 1 | 8.2.2 | `qemu/b/qemu-8.2.2-detsim-b.patch` (2 files), `qemu/d/qemu-8.2.2-detsim-d-smp-replay.patch` (8 files, 143 lines) | QEMU project (community; 8.2 is an EOL LTS) | **medium** — release is EOL, patches small | we already carry the diffs; rebase onto current QEMU | 1–3 days per QEMU bump |
| **sched_ext / BPF kernel ABI** | 1 | 6.12.99 in-tree (`CONFIG_SCHED_CLASS_EXT`, struct_ops) | `detsched.bpf.c`, `detsched2.bpf.c` | kernel.org | **medium** — ABI still evolving post-6.12 | in-tree, our code; re-port per kernel bump | 0.5–1 day per bump |
| **Lean 4 + lake** | 1 | `leanprover/lean4:v4.36.0`, **zero lake packages** | none | Lean FRO | low | toolchain tarball is self-contained; nothing to take over | 0 |
| **CBMC** | 1 (optional gate) | 5.95.1 (egress-a), 6.11.0 (local) | 10 harnesses in `formal/cbmc/` | Amazon / Diffblue | low | gate is already optional (`WB_REQUIRE_CBMC=0` skips) | 0 |
| **Go toolchain + modules** | 1 | Go 1.22 (`cluster`, `qemu/b`), 1.24 (`deploy/operator`); raft v1.7.2; k8s 0.31.1 / controller-runtime 0.19.0 | none (replaces `detsim_rng`? no) | Go team / IBM-HashiCorp / k8s SIG | low | `go mod vendor` (not done yet) | 1 h |
| **Python 3** (tooling) | 1 | system 3.12/3.13, stdlib only (+ `pika`, `boto3` in 2 pilot drivers) | n/a | PSF | none | n/a | n/a |
| **clang-18 / LLVM-18** | 1 (BPF only) | 18 | none | LLVM | low | research exception; not used for our C/C++ | n/a |
| **libbpf 1.x / libelf / zstd** | 1 | distro | none | libbpf (kernel mirror) | low | laneA E2 already removed it (`scxraw.c`: raw `bpf()`) | done on x86 |
| **busybox** | 1 | distro | none | busybox | low | initramfs userland only | tiny |
| **Alpine `vmlinuz-virt`** (v3.20 netboot) | 1 | fetched by `cluster/scripts/get_kernel.sh` | none | Alpine | low | any small kernel image; QEMU TCG guest only | tiny |
| **Kubernetes / Chaos Mesh / k3s / Helm** | 2 | kubeadm v1.32.13, Chaos Mesh CRs, k3s | none | CNCF / k8s SIG | n/a | swap/redump CRs | n/a |
| **14 app pilots** | 2 | see §3 | none | their projects | n/a | swap workload | n/a |

## 2. Build-time and lane dependencies in detail

### 2.1 FTLC (Fil-C) — the compiler (Tier 0)

- **Used for**: everything we build — `wb` (C++23), `harness/`, `oracle/`, `covloop/`,
  `shared/*` selftests, all kernel-lane user programs (`detsim_eff.c`, `workload*.c`,
  `scxraw.c`), the eBPFOS minimal repro, the Lean differential probes
  (`FTLC=` env in `formal/verify.sh`, `formal/diff/*.py`), and the `wb-runner` Docker image.
- **Pinned version**: **floating**. Versions in evidence: `0.4.22` (clean-room run,
  `docs/quickstart-transcript.txt`), `0.5.9` (`ftlc-a64-linux`, arm64 OrbStack),
  `0.5.11` (app pilots), `0.6.1` (acceptance refresh, sha256 `f56505e5…33ccee`).
  `skills/world-balance/SKILL.md` and `.github/workflows/*.yml` install "latest".
  The Mac binary auto-updates daily (`~/.capy/work/ftlc-update/update.sh`).
- **Patches we carry**: none. Two known limits shape our code: `-shared` is refused
  (blocks `.so` targets — Postgres `regress.so`, memcached `-levent`, libbpf), and the
  Mach-O host binary cannot emit Linux ELF (`ftlc-a64-linux` / `ftlc-x64-linux` needed).
- **Upstream**: Fil-C by Filip Pizlo (rysana.com; source `github.com/pizlonator/fil-c`).
  Active, fast-moving, one person.
- **Risk**: the highest in the list, not because it may be abandoned but because the
  **version floats under us** and releases several times a day. A compiler change has
  already moved trace hashes (acceptance item 3: `3d1b9ab5…` → `e73affc5…` after tracer
  changes, `a3f7bcf5…` → `25cdde7e…`).
- **Takeover**: (1) pin the binary we build the release with by sha256 in the repo
  (`tools/ftlc.lock` with x64/a64 sha256) — zero effort, do now; (2) if the site or the
  author disappears, the compiler source and the release binaries are mirrored by us;
  (3) last resort is a fork of `fil-c` — its runtime/GC and linear (Fil-C) memory model are the part we depend on
  (`formal/EffectHandle.lean` models our linear API; the runtime is what `-pthread`
  and the GC exercises), so a fork must carry that.

### 2.2 Linux 6.12.99 + our patch set (Tier 0)

- **Used for**: the deterministic guest kernel — x86_64 under QEMU/KVM (`bzImage.rng2`,
  sha256 `21f350db…d860fe`) and arm64 under QEMU `-M virt -accel hvf` (`Image`).
  Provides §3.3 of the spec: virtual clock at the syscall boundary, vDSO → syscall
  fallback, kernel-side seeded RNG, fmod_ret `time()`, sleep-skip + virtual clock
  advance, sched_ext FIFO/seeded buckets, and the FLT-1..6 fault engine's BPF hooks.
- **Pinned version**: source `linux-6.12.99.tar.xz`, sha256
  `6a477222c132033381cda981eb0127f29fbcbba17e820283bc21290f8e408629`
  (`docs/spec.md` §3.3, `kernel/arm64/README.md:73`).
- **Candidate LTS 6.18.71** (2027-01-01): sha256
  `d11c81147c62c5e79497a5b21c53e157cc76ffca768b677f52d8433664896536`. The patch set
  forward-ports (x86 vDSO parameter signature and the `random.c` `struct chacha_state`
  anchor need the new variants; sched_ext kfuncs renamed, `detsched*` build with
  `-DDETSIM_SCX_618`). A4 `ccaf76fe843c8580`, seed 2 `7324d7c671fed1c5`, TTL
  `162380f3d28e8884` and the ablations/formal/sanity all pass locally on x86, but the
  SMP seeded `workload_mt` arm is nondeterministic on 6.18's sched_ext task model —
  parked at that gate. Record: `docs/kernel-upgrade-6.18.md`.
- **Patches we carry** (all in-repo, applied by Python text-substitution scripts):
  - x86 vDSO → syscall: `kernel/laneA/src/apply_patches.py` on
    `arch/x86/include/asm/vdso/gettimeofday.h` (`arch_vdso_clocksource_ok` → `false`),
    `arch/x86/entry/vdso/vclock_gettime.c` (`__vdso_time` → `clock_gettime_fallback`),
    `kernel/time/timekeeping.c` (`ALLOW_ERROR_INJECTION(ktime_get_real_seconds)`).
  - Kernel RNG: `kernel/a3/src/apply_rng_patch.py` (identical file
    `kernel/arm64/src/apply_rng_patch.py`) on `include/linux/sched.h`,
    `include/linux/random.h`, `drivers/char/random.c` (3 hunks), `kernel/fork.c`,
    `fs/proc/base.c` (2 hunks) — the per-task SplitMix64 stream, `detsim_rng.seed=` cmdline,
    `/proc/<pid>/detsim_rng`.
  - arm64 vDSO: `kernel/arm64/src/apply_arm64_vdso_patch.py` on
    `drivers/clocksource/arm_arch_timer.c` (`VDSO_CLOCKMODE_NONE`) and
    `arch/arm64/kernel/vdso/vgetrandom.c` (always syscall).
  - arm64 `ALLOW_ERROR_INJECTION`: `kernel/arm64/src/apply_arm64_misc_patch.py`.
  - Kconfig (`kernel/arm64/README.md:80`): `BPF_SYSCALL BPF_JIT BPF_EVENTS
    DEBUG_INFO DEBUG_INFO_BTF DEBUG_INFO_DWARF5 SCHED_CLASS_EXT FTRACE_SYSCALLS
    FUNCTION_TRACER DYNAMIC_FTRACE FTRACE BPF_STREAM_PARSER FPU -RANDOMIZE_BASE
    KPROBES KPROBE_EVENTS PERF_EVENTS FUNCTION_ERROR_INJECTION BPF_KPROBE_OVERRIDE`.
  - The kernel itself is built with its own toolchain (a freestanding kernel cannot be
    built by FTLC — acknowledged exception in `kernel/README.md`). Only *our* code is
    FTLC-only; the BPF objects `detsched*.bpf.o` are clang-18 (research exception).
- **Upstream owner**: kernel.org longterm / stable team. **Last activity**: continuous.
  **Risk**: not abandonment — **EOL of the 6.12 LTS line**. kernel.org's longterm list
  currently ends at 6.12.x; its 2-year projected window runs out around now (Jan 2027).
  Future security fixes will land in a newer LTS (6.18/7.x); a bump is due.
- **Takeover**: we already own the patch set and the recipe. Missing pieces: the
  one-shot build script has `/home/boxd/...` paths hard-coded (`apply_patches.py:3`,
  `apply_rng_patch.py:12`) and `docs/spec.md` §3.3 lists a single-writer build script as
  a required deliverable — this is the cheapest thing to vendor now.
- **How to bump**: see §5.

### 2.3 eBPFOS 7.1.8 — kernel fork + component runtime + release bundle (Tier 1)

- **Used for**: the component layer that makes a *per-cgroup/per-netns* fastpath
  deterministic (virtual clock / getrandom / sleep / yield components; sched_class
  replacement; apache-fastpath 17.36–17.67× native, redis-get). Proven contracts in
  `formal/Ebpfos.lean`; measurements in `docs/ebpfos-5level.md`.
- **Version pinned**: three artifacts, all version-locked:
  - CLI + bundle tool: `eunomia-bpf/ebpfos` @ `7059abd` (built into a venv by
    `kernel/ebpfos/setup.sh`);
  - kernel fork: `eunomia-bpf/ebpfos-linux` @ `342807e`, branch `ebpfos/v7.1.8`
    (a Linux 7.1.8 source tree with the eBPFOS livepatch/verifier work);
  - release bundle v0.1.0 (1.6 GB): `aot.bzImage` `cfc58846…9b8d`,
    `native.bzImage` `8f5b7c65…ca9`, `rootfs.tar.gz` `e4ff415a…cae7`,
    `manifest.json` `d2a8fe24…bb34`, plus 6 more — full list
    `kernel/ebpfos/expected/bundle.sha256`; fetched from the GitHub release
    `https://github.com/eunomia-bpf/ebpfos/releases/download/v0.1.0/ebpfos-x86_64.tar.gz`.
- **Patches we carry**: `kernel/ebpfos/ptview-5level.patch` (sha256 `5eec62fa…c395d7ca`)
  against `kernel/ebpfos/ptview.c` — adds the P4D level to `map_page()` on LA57 hosts and
  rejects non-present/huge leaves (crash `copy_table+0x8f`). Also validated boot-arg
  workaround `no5lvl` / `-cpu host,la57=off`. The patched kernel image is pinned:
  bzImage sha256 `6a87402b…29cbff`, built with `LLVM=-18` from rung `04-isolation` +
  `CONFIG_X86_5LEVEL=y`.
- **Upstream owner**: `eunomia-bpf` organization; main developer `yunwei37` (Yunwei Mao).
  **Last activity**: very active — commits to `ebpfos` through 2026-12-15/27, kernel
  submodule pin advancing weekly (`#286` alone pins 11 verifier changes), v0.1.0 is a
  **pre-release**. **Risk: high** — pre-1.0 API, single maintainer, kernel submodule
  float, a 1.6 GB bundle hosted only as a GitHub release asset.
- **If upstream stops**: three levels.
  1. *Keep the lane alive*: fork `ebpfos` at `7059abd` and `ebpfos-linux` at `342807e`
     into `hu00yan/` (private), mirror the 1.6 GB bundle to our own storage; the repo
     already reproduces the patch build from source (`build-patched-kernel.sh`).
  2. *Own the fix*: our only kernel-side patch is 5-level paging in `ptview.c`; upstream
     has since rewritten the same area repeatedly, so re-derive it against the fork
     (hours).
  3. *Drop the lane*: the eBPFOS component layer is optional to v1.0 — the kernel route
     (§2.2) and the userspace lane do not depend on it; only the 10× HTTP/Redis arm and
     the `EBPF-1` component row in the proof matrix cite it. The Lean contracts
     (`Formal/Ebpfos.lean`) are about our component semantics, not upstream code — they
     survive the drop; the measured 17.36–17.67× numbers would be marked un-reproducible.
- **Effort**: fork+mirror 0.5 day; rebuild patched kernel from fork ~1 h; re-pointing
  `verify.sh` pins 0.5 day; full takeover incl. re-porting the patch through upstream
  refactors 3–8 days.

### 2.4 QEMU 8.2.2 — two patches (Tier 1)

- **Used for**: (a) deterministic TCG `-icount` guest config (lane B2/B3, cluster QEMU
  arm, snapshot tree); (b) mid-run `savevm`/`loadvm` under record/replay (single vCPU,
  SNP-1, `H_record == H0 == H1 == H2`, 4-node snapshot tree `wb tree`); (c) SMP
  record/replay (`-smp 2` record == replay, lane D).
- **Version pinned**: 8.2.2. `wb doctor` looks for `~/qemu-8.2.2/build/qemu-system-x86_64`
  (`src/wb/cmd_doctor.cpp:138`, `qemu/tree/detsim-tree --qemu` default). Host distro
  QEMU 8.2.2 (Debian `1:8.2.2+ds-0ubuntu1.20`) is the unpatched fallback; the Mac's
  QEMU 11.1.2 runs the arm64 HVF route (no patches needed). **Not pinned by sha256**
  anywhere in-repo — the recipe is `qemu/snapshot-time-travel.md` + the two patches.
- **Patches we carry**:
  - `qemu/b/qemu-8.2.2-detsim-b.patch` — 2 files: `replay/replay-snapshot.c`
    (`replay_can_snapshot()` true in PLAY), `hw/i386/kvmvapic.c` (skip vAPIC TPR reporting
    under replay). The snapshot/time-travel patch.
  - `qemu/d/qemu-8.2.2-detsim-d-smp-replay.patch` — 8 files, 143 added lines
    (`system/vl.c` drops the `smp` replay blocker; new `EVENT_SWITCH_CPU` replay event in
    `replay/replay.c`, `replay/replay-internal.h`, `include/exec/replay-core.h`;
    RR scheduler fixes in `accel/tcg/tcg-accel-ops-rr.c`; icount timer
    `accel/tcg/tcg-accel-ops-icount.c`; `accel/tcg/cpu-exec.c`;
    `target/i386/helper.c`).
- **Upstream owner**: QEMU project (community; stable branches by the release team).
  **Last activity**: QEMU 8.2 was an LTS branch (released Dec 2023) whose support window
  has closed; 8.2.2 is from June 2024. **Risk: medium** — not abandonment, but the
  baseline is old/EOL; the patches are small and textual, so they are also fragile
  against the specific 8.2.2 context.
- **Takeover**: the diffs are already ours and in-repo. If upstream QEMU stops (it
  won't), keep the source tarball sha256 and build from our patches. The realistic work
  is **re-basing onto a current QEMU**: `b` is 2 hunks, `d` is 8 hunks touching replay
  internals — upstream record/replay and icount code does change, so budget 1–3 days
  and re-measure SNP-1 + lane D hashes.
- **Also needed**: `blkreplay` block driver / `filter-replay` net filter (in-tree QEMU),
  `qemu-utils`/`qcow2` for the snapshot orphan disk.

### 2.5 sched_ext and the BPF kernel ABI (Tier 1)

- **Used for**: deterministic scheduling in the kernel lane — `detsched.bpf.c` (plain
  FIFO, single vCPU) and `detsched2.bpf.c` (SMP seeded buckets, mode 0/1/2, order hash
  `37788dc3beda20f5` equal on x86 and arm64). Loaders: `scxrun` (libbpf, arm64) and
  `kernel/laneA/src/scxraw.c` (FTLC-only, raw `bpf()`, no clang/libbpf — the E2 loader).
  Fault engine uses `fmod_ret` + `bpf_override_return` on syscall wrappers.
- **Pinned**: in the 6.12.99 tree (`CONFIG_SCHED_CLASS_EXT=y`, error-injection
  whitelist entries added by our patch). The BPF programs are compiled by clang-18
  against the kernel-generated `vmlinux.h` — an explicit research exception to FTLC-only
  (`kernel/README.md`, `kernel/arm64/README.md:116`).
- **Upstream**: kernel.org. **Risk: medium** — sched_ext landed in 6.12 and its
  struct_ops ABI/kfuncs changed in later releases; each kernel bump should expect to
  touch `detsched*.bpf.c` and the `pt_regs` offsets (`sys_exit` offsets: x86 syscallno
  +120 / `rdi` +112; arm64 syscallno +280 / `orig_x0` +272 / args at +0,+8,+16 —
  `kernel/arm64/README.md`).
- **Takeover**: portable code in our tree; no external owner needed.

### 2.6 Lean 4 + lake (Tier 1, proof gate)

- **Used for**: `formal/` — 36 Lean files, the entire proof matrix (`Detsim`, `Clock`,
  `Rand`, `Sched*`, `Fault`, `Oracle*`, `Lockstep`, `Snapshot`, `Cov`, `Ebpfos`,
  `ChaosMesh`, …), plus `seedhash`/`oracle-verify`/`contractsim`/`chaos-verify` executables
  used by the differentials.
- **Pinned**: `formal/lean-toolchain` = `leanprover/lean4:v4.36.0`.
  `formal/lake-manifest.json` has `"packages": []` — **zero lake dependencies, no mathlib**.
- **Owner / activity**: Lean FRO; v4.36.0 is current. **Risk: low**; the only external
  fetch is elan + the toolchain itself (`formal/verify.sh` needs `lake` on PATH).
- **Takeover**: none needed. Keep the toolchain version file; if elan disappears the
  release tarball can be fetched from GitHub or mirrored (~200 MB).

### 2.7 CBMC (Tier 1, optional gate)

- **Used for**: code-level refinement of the 10 shared C cores
  (`formal/cbmc/run.sh`: `seed_grammar` 98, `kfault_core` 8, `inv` 7, `seed_core` 8,
  `vclock_core` 17, `timerq_core` 21, `eff_core` 22, `fault_core` 14, `trace_decide` 29,
  `ptrace_state` 14 assertions = 238).
- **Pinned**: by evidence only — `cbmc 5.95.1` on egress-a (acceptance item 2),
  `6.11.0` locally on macOS (`formal/README.md:566`; two harnesses do not parse against
  the macOS SDK there, `formal/README.md:568`). Not installed by `make formal`; the gate
  is skipped unless `WB_REQUIRE_CBMC=1`.
- **Upstream**: maintained by Amazon with Diffblue heritage; active. **Risk: low.**
- **Takeover**: not needed — if CBMC is unavailable the gate prints
  `[cbmc] NOT MEASURED` and exits 0; the Lean proofs are the primary artifact.

### 2.8 Go toolchain and modules (Tier 1, two peripheral components)

Three Go modules; the product `wb` is C++ and does not import them.

| Module | What it is | Go | Third-party deps |
|---|---|---|---|
| `cluster/go.mod` | multi-node lockstep simulator (`multid`, `guestd`, `wallmulti`), `wb multi` calls it via `python3 cluster/scripts/verify.py` | 1.22 | **none** (stdlib) |
| `cluster/raft/go.mod` | real `hashicorp/raft` demo in 3 QEMU guests (`raftkv`, `relay`) | 1.22 | `github.com/hashicorp/raft v1.7.2` + 9 indirect (`go-metrics`, `go-hclog`, `go-msgpack/v2`, `golang.org/x/sys`, …) |
| `deploy/operator/go.mod` | Kubernetes operator (`DeterministicRun` CRD → Job) | 1.24 | `k8s.io/{api,apimachinery,client-go} v0.31.1`, `sigs.k8s.io/controller-runtime v0.19.0` + ~55 indirect |
| `qemu/b/go.mod` | TCG probe (`probe.go`), provenance only | 1.22 | none |

- **Pinned**: `go.mod`/`go.sum` committed; **not vendored** (`go mod vendor`). 
- **Owner / activity**: Go (Google); HashiCorp Raft moved to IBM and is in low-churn
  maintenance; k8s modules release every ~4 months. **Risk: low**; the one practical risk
  is a proxy/mirror outage during a rebuild.
- **Takeover**: `go mod vendor` in `cluster/raft` and `deploy/operator` (≈ a few MB),
  or rely on the module checksum DB plus a local `GOMODCACHE` mirror. Effort: 1 hour.

### 2.9 Python 3 (Tier 1 tooling, not runtime)

- **Core product**: **none**. `wb` itself is one C++23 binary; the seed parser,
  oracle and covloop are C++ (`skills/world-balance/SKILL.md`: "no python needed").
- **Used for**: (a) formal differentials and generators in `formal/diff/*.py`,
  `diff_seed_hash.py`, `gen_chaosmesh_vectors.py` — stdlib only; (b) kernel patch
  *scripts* (`apply_*_patch.py`) — stdlib; (c) cluster/raft orchestration scripts
  (`cluster/scripts/*.py`, `cluster/raft/*.py`) — stdlib, incl. a hand-rolled `QMP`
  client over a unix socket; (d) the x86 A4 initramfs currently ships `/usr/bin/python3.12`
  and `../a2/src/scxrun.py` to load `detsched.bpf.o` via `ctypes` + `libbpf.so.1`
  (`kernel/a4/src/build.sh`) — **this is the one place a Python runtime is inside a
  guest**; arm64 already uses the C `scxrun`; (e) two pilot drivers import `pika`
  (`apps/rabbitmq/rabbitmq_driver.py`) and `boto3` (`apps/minio/minio_driver.py`);
  (f) `wb` shells out to `python3` for `wb multi` (`src/wb/cmd_ext.cpp:109`).
- **Pinned**: system Python 3.12/3.13; no requirements files. **Risk**: none.
- **Takeover**: n/a. Post-port cleanup candidate: the x86 A4 initrd Python loader and
  `wb multi`'s Python call (see §4).

### 2.10 Native build tools and libraries around the kernel lane (Tier 1)

| Tool | Used for | Pinned | Takeover |
|---|---|---|---|
| clang-18 / lld-18 (LLVM 18) | BPF objects `detsched*.bpf.o`; eBPFOS patched-kernel build (`LLVM=-18`) | distro 18 | exception to FTLC-only; only for BPF/kernel builds |
| libbpf 1.x, libelf, libzstd, libffi, libexpat | `scxrun`/`scxload*` link system libbpf (`kernel/arm64/src/scxrun.c`, `kernel/a2/src/scxload2.c`), initramfs copies them in | distro | `scxraw.c` shows the removal path on x86 |
| `libelf-dev`, `dwarves`/`pahole`, `bc`, `bison`, `flex`, `make` | eBPFOS kernel build BTF | distro (Ubuntu 24.04) | trivial |
| busybox | initramfs userland (date consumer for the vDSO test) | distro copy in scripts | trivial |
| `cpio`, `gzip`, `curl` | initramfs packing, kernel fetch | distro | trivial |
| QEMU TCG `blkreplay`, `filter-replay` | device determinism (block/net) | in-tree QEMU | n/a |

### 2.11 Alpine `vmlinuz-virt` (guest kernel for the TCG lanes)

- **Used for**: the TCG record/replay/snapshot-tree guests (`qemu/tree`,
  `build-initramfs.sh`), the cluster QEMU arm (`cluster/scripts/get_kernel.sh`), lane D.
- **Pinned**: URL `https://dl-cdn.alpinelinux.org/alpine/v3.20/releases/x86_64/netboot/vmlinuz-virt`
  — **not sha256-pinned**, fetched on demand into `cluster/.cache/` (gitignored).
- **Risk**: low (Alpine keeps releases for years), but there is no recorded hash, so a
  silent change would change TCG/raft hashes.
- **Takeover**: any x86_64 bzImage boots; pin the sha256 and keep a copy.

## 3. Verification-corpus dependencies (Tier 2 — test subjects, not build deps)

These are real upstream binaries we run *as workloads*. They appear in `docs/apps/*.md`;
they are not imports, and their disappearance means swapping a workload, not taking
anything over. Listed here so the inventory is complete:

| Subject | Version | Lane |
|---|---|---|
| Kubernetes | kubeadm v1.32.13, 3 nodes, Flannel, k3s, containerd | k8s e2e (`deploy/k8s`, `docs/k8s-e2e-egress-a.md`) |
| Chaos Mesh CR schema | examples in `deploy/k8s/examples/`, `seed/examples/chaosmesh/` | `wb seed from-chaosmesh` (141 CR vectors in `formal/ChaosVectors.lean`) |
| Helm | 3.x | chart template/install |
| etcd | v3.5.21 | pilot |
| CoreDNS | 1.12.1 | pilot |
| Redis | 7.0.15 | pilot |
| PostgreSQL | 17.12 | pilot |
| memcached | 1.6.38 | pilot |
| nginx | 1.24.0 | pilot |
| RabbitMQ / Erlang | 3.12.1 / 25.3.2.8 | pilot |
| MinIO | see `docs/apps/minio.md` | pilot |
| Kafka / JDK | KRaft broker, JDK 21 | pilot |
| DuckDB | 1.1.3, 2.0.1 | pilot |
| CPython | 3.13 | pilot |
| Node.js | 22.23.5 | pilot |
| SQLite | 3.55.0 amalgamation (FTLC-built) | pilot |
| TiDB / TiUP | playground v8.5.8 | pilot |
| Envoy | 1.40.2 | pilot |

## 4. Python / Go tooling still present after the port

The v1.0 product is one FTLC-built C++23 binary; these are the leftovers and why they
are still there:

| Piece | Language | Why it exists | Verdict |
|---|---|---|---|
| `formal/diff/*.py`, `diff_seed_hash.py`, `diff_task_prio.py`, `gen_chaosmesh_vectors.py` | Python stdlib | Lean↔C↔Python differentials — the *point* is an independent implementation | keep |
| `kernel/*/src/apply_*_patch.py` (5 scripts) | Python | kernel patch applier (text substitution) | keep; move home paths to args |
| `cluster/scripts/*.py`, `cluster/raft/*.py` | Python stdlib | QEMU/QMP lockstep + raft orchestration | keep (peripheral) |
| `qemu/b/exp*.py`, `qemu/b2/src/*.py`, `qemu/b3/src/*.py` | Python | lane B measurement drivers, provenance | keep (provenance) |
| `kernel/ebpfos/{setup,verify}.sh` + `repro/*.py` | sh + Python | eBPFOS lane harness (upstream's vmwrap is Python) | keep |
| `apps/*` drivers + `docs/apps/scripts/*` | Python/C | pilot drivers (2 need pip: `pika`, `boto3`) | pilot-only, not installed by any gate |
| **x86 A4 initramfs `python3.12` + `scxrun.py` + system `libbpf.so.1`** | Python in guest | loads `detsched.bpf.o` via ctypes/libbpf | **drop**: arm64 already uses C `scxrun`, laneA `scxraw.c` shows the FTLC-only raw-`bpf()` route |
| **`wb multi` calls `python3 cluster/scripts/verify.py`** | C++ → Python | multi-node arm glue | **candidate**: move into `wb` or an FTLC helper |
| `cluster/` (`multid`, `guestd`, `wallmulti`), `cluster/raft` (`raftkv`, `relay`), `deploy/operator`, `qemu/b/probe.go` | Go | lockstep simulator, raft demo, k8s operator, TCG probe | keep as-is (not part of `wb`) |
| `deploy/operator/bin/wb-operator` | Go binary, 57 MB **committed** | prebuilt operator | remove from git; build on demand |

There is no Rust anywhere (`*.rs` absent). No Go/Python is imported by `wb`.

## 5. Kernel upgrade playbook (new Linux LTS)

The guest kernel is the only dependency whose upgrade changes behaviour under every
kernel-lane hash. This is the checklist derived from the files we patch.

### 5.1 What must be re-patched, file by file

| Area | File(s) (6.12.99) | Patch source | What can break on a bump |
|---|---|---|---|
| x86 vDSO fast path | `arch/x86/include/asm/vdso/gettimeofday.h` | `kernel/laneA/src/apply_patches.py` | `arch_vdso_clocksource_ok` may be renamed/moved; check `vgetrandom` vDSO path too (newer kernels add a vDSO `getrandom`, which must also fall back) |
| x86 `time()` | `arch/x86/entry/vdso/vclock_gettime.c` | same | `__vdso_time` wrapper may change |
| error-injection whitelist | `kernel/time/timekeeping.c` (`ALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO)`) | `apply_patches.py` / `apply_arm64_misc_patch.py` | `EXPORT_SYMBOL_GPL` anchor; signature may move |
| arm64 vDSO clock | `drivers/clocksource/arm_arch_timer.c` (`vdso_default = VDSO_CLOCKMODE_NONE`) | `apply_arm64_vdso_patch.py` | vDSO clock-mode refactor |
| arm64 vDSO getrandom | `arch/arm64/kernel/vdso/vgetrandom.c` | `apply_arm64_vdso_patch.py` | 6.12 has CHACHA vDSO getrandom; newer kernels may restructure |
| **kernel RNG** (both arches) | `include/linux/sched.h`, `include/linux/random.h`, `drivers/char/random.c` (3 hunks), `kernel/fork.c`, `fs/proc/base.c` (2 hunks) | `apply_rng_patch.py` | **highest risk**: `random.c` was rewritten across 6.6–6.12 (per-NUMA pools, `crng_make_state`, batched entropy); text anchors are the most likely to fail |
| eBPFOS kernel fork | `kernel/ebpfos/ptview.c` | `kernel/ebpfos/ptview-5level.patch` | only when moving the eBPFOS pin (`ebpfos-linux` @`342807e` → new); upstream rewrote ptview heavily, re-derive |
| Kconfig | arm64 list at `kernel/arm64/README.md:80` | — | `SCHED_CLASS_EXT` may change symbol; `BPF_KPROBE_OVERRIDE`, `FUNCTION_ERROR_INJECTION`, BTF required |
| BPF program ABI | `detsched*.bpf.c` (struct_ops), `detsim_eff.c` (`pt_regs` offsets, syscall numbers, kfunc/BTF walker), `shared/kfault_bpf_core.h` | in-repo | sched_ext struct_ops/kfunc ABI changes between releases; arch offsets must be re-derived (x86 `rdi` +112, syscallno +120; arm64 args +0/+8/+16, `orig_x0` +272, syscallno +280) |

### 5.2 Order of work

1. Fetch the new tarball, record its sha256 in `docs/spec.md` §3.3.
2. Run the 5 patch scripts; fix any anchor that no longer matches (expect `random.c`).
3. Build `defconfig` + Kconfig list for **arm64** and the x86 config (`bzImage.rng2`
   recipe: `apply_rng_patch` + x86 vDSO patch + `CONFIG_BPF_KPROBE_OVERRIDE=y` +
   `CONFIG_SCHED_CLASS_EXT=y` + BTF).
4. Rebuild the initramfs (`kernel/a4/src/build.sh`, `kernel/arm64/src/build_initrd.sh`)
   and the BPF objects with clang-18 against the new `vmlinux.h`.
5. Run the acceptance battery (§5.3), then refresh the pinned hashes in
   `docs/spec.md` §2/§5 and `docs/acceptance-v1.0.md` item 4/8.
6. Re-measure speed (must be ≥ 0.62× full stack, light 0.39× x86 / 0.61×–0.66× arm64).

### 5.3 Acceptance runs that must pass after a bump

Run on a KVM box (x86) and the arm64 route (OrbStack/HVF), FTLC for all user programs.

| Gate | Command (as recorded) | Pin / pass criterion |
|---|---|---|
| x86 A4 integration | `bash kernel/a4/src/run3.sh bzImage.rng2 1 13 1 1 workload 1` ×100 | 100/100 `ccaf76fe843c8580`; seed 2 ×20 `7324d7c671fed1c5` |
| x86 TTL (TMR-1) | same, `workload_ttl` | 100/100 `162380f3d28e8884`, `TTL ok=1 loops=595 bad=0` |
| x86 MT (SMP sched_ext) | `workload_mt` + `detsched2.bpf.c`, `-smp 4` mode 2 | 100/100 `e26f6da95af64123`, order hash `37788dc3beda20f5` |
| arm64 parity | `kernel/arm64/src/run.sh 1 13 1 1 1 0 workload` ×100, `run_novdso.sh` | **the same four digests** as x86; all ablations nondeterministic |
| Fault arms | `workload_faults.c`, 5 seeds (no fault, clock.jump, disk.errno, net.loss, proc.pause) | per-arm hashes may move on rebuild (noted in `kernel/a4/README.md`); semantics must match and arm64 == x86 |
| Ablations | drop vDSO / clock hook / RNG / fmod_ret / timer / sched_ext | each arm must be **nondeterministic** (10/10 or 6/6 distinct) |
| Speed | `speed/` guest full stack | ≥ 0.62× host native (x86), 0.61× (arm64); `mitigations=off pti=off` |
| Fault-core differential | `net.loss at=1 pct=<5..90>` sweep | loss flips at pct 10 (seed 1) / 50 (seed 2), matching `fc_roll` |
| Proof gate | `make formal` (with `WB_REQUIRE_CBMC=1` on a Linux host) | `verify: ALL OK`, `lake build` zero `sorry`, CBMC 10/10 |
| Userspace unaffected | `harness/tests/sanity.sh`, `./demo.sh` | 25 passed / 0 failed; demo `OK` 2 s |
| eBPFOS lane (only if its kernel pin moves) | `kernel/ebpfos/verify.sh --with-patched-kernel` | 4 arms PASS, `max_arch_pfn = 0x10000000000` |

### 5.4 Effort estimate per bump

| Step | Clean bump (anchors match) | Dirty bump (`random.c` / sched_ext ABI changed) |
|---|---|---|
| tarball + pin + patch scripts | 0.5 day | 2–3 days |
| x86 + arm64 builds (`Image` ~10 min, patched eBPFOS ~10 min if included) | 0.5 day | 1 day |
| BPF objects / `detsim_eff.c` offset re-derive | 0.5 day | 1–2 days |
| acceptance battery (100-run arms ×2 arches ≈ 1 h compute) | 0.5 day | 1 day |
| doc/hash refresh | 0.25 day | 0.5 day |
| **Total** | **~2–3 days** | **~5–8 days** |

A standalone eBPFOS kernel bump is a separate 0.5–1 day (rebase
`ptview-5level.patch`, rebuild with `LLVM=-18`, re-run `verify.sh`).

## 6. Recommendations

### Vendor now (do these in the next work item)

1. **Pin FTLC by sha256** for `ftlc-x64-linux` and `ftlc-a64-linux` in the repo
   (`tools/ftlc.lock`, with the release version the v1.0 numbers were measured on —
   `0.6.1`), mirror those two binaries to our storage, and make `skills/` + the CI
   templates use the pinned version instead of `latest.txt`. This is the #1 risk because
   the compiler floats daily and has already moved trace hashes.
2. **Make the kernel recipe self-contained**: replace the `/home/boxd/...` and
   `/home/huyan00/...` defaults in the 5 `apply_*_patch.py` scripts with a single
   `kernel/build.sh <arch> <src-dir>` driver, and pin the source tarball sha256 there
   (spec §3.3 already requires this).
3. **Mirror the eBPFOS inputs**: fork `eunomia-bpf/ebpfos` @`7059abd` and
   `eunomia-bpf/ebpfos-linux` @`342807e` to a private remote, and copy the v0.1.0 bundle
   (1.6 GB) to our own storage; keep the sha256 list in-repo as it is.
4. **Pin the two guest images by sha256**: Alpine `vmlinuz-virt` v3.20 netboot and the
   patched QEMU 8.2.2 source tarball (currently only a version, no hash).
5. **`go mod vendor`** for `cluster/raft` and `deploy/operator` (and drop the 57 MB
   committed `deploy/operator/bin/wb-operator` binary from git).

### Watch

- **Kernel 6.12 LTS EOL** — schedule the bump to the next LTS (§5); ~2–3 days clean.
- **eBPFOS** — single-maintainer, pre-1.0, kernel submodule moving weekly; any new pin
  must be re-tested through `verify.sh` before adoption, and we should not treat its
  API as stable.
- **FTLC** — re-run `make formal` + the kernel battery on every FTLC bump used for a
  release; keep the last good binary.
- **sched_ext struct_ops ABI** — tie to the kernel bump.
- **QEMU 8.2 EOL** — rebase `b` and `d` onto a current QEMU when a bump is next needed
  (1–3 days; measure SNP-1 + lane D).
- **Lean toolchain** — bump only with the proof gate green; zero lake deps means no
  package risk.

### Drop

- **Python runtime in the x86 A4 initramfs** (`python3.12` + `scxrun.py` + system
  `libbpf.so.1`): arm64 already uses the FTLC C `scxrun`, and `laneA/src/scxraw.c`
  proves the raw-`bpf()` loader works with no clang/libbpf — port that to x86 A4.
- **`wb multi` shelling out to Python** (`src/wb/cmd_ext.cpp:109`): fold the multi-node
  verification into the C++ CLI.
- **The 57 MB committed operator binary** (`deploy/operator/bin/wb-operator`) — a build
  artifact, not a dependency; build on demand.
- **Unused provenance scripts** (not blocking): `kernel/a2/` (superseded by
  `laneA` E2), `qemu/b/exp*.py` (kept only as the lane B record).
- **CBMC as a hard gate** stays optional — it is a convenience refinement; the Lean proofs
  and the differentials carry the claim without it.

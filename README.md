# world-balance

[![formal](https://github.com/hu00yan/world-balance/actions/workflows/formal.yml/badge.svg?branch=main)](https://github.com/hu00yan/world-balance/actions/workflows/formal.yml)
[![world-balance](https://github.com/hu00yan/world-balance/actions/workflows/world-balance.yml/badge.svg?branch=main)](https://github.com/hu00yan/world-balance/actions/workflows/world-balance.yml)

> alias: **haschwalth**

Determinism testing for Linux binaries, from a plain userspace tool up to kernel-level
deterministic time and RNG. Same seed → same trace; inject faults at any syscall sequence
point; check invariants; explore the fault-plan space with coverage feedback.

Everything here is the productized result of the `detsim` swarm (lanes A, A3, B/B2, F, F3,
FORM, G/G2, H2, harness, eBPF) — every piece below carries the measurement that proved it
and the command that reproduces it.

## 60-second quickstart

Prerequisites: Linux x86_64 (the userspace tracer), `make`, FTLC (`ftlc` on PATH or
`~/ftlc`). Nothing else. arm64 (Apple Silicon) is the kernel-level route — see "arm64" below,
`docs/arm64-parity.md` and `docs/arm64-port.md`.

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh
```

`./demo.sh` builds with FTLC and runs the whole loop — build + `wb doctor`, same seed twice,
inject a fault, oracle hit, coverage loop. Verbatim output on a clean checkout
(egress-a, Linux 6.18 x86_64, FTLC 0.4.22, 2026-12-31; **1 s wall**):

```text

== [0/4] build with FTLC + doctor
$ make -j8
built wb + harness + oracle + covloop workloads (0s)
$ ./wb doctor
[OK  ] runtime                          C++23 / FTLC single binary
[OK  ] platform                         Linux/x86_64
[OK  ] ftlc                             /home/boxd/ftlc — ftlc 0.4.22 (x64-linux)
[OK  ] harness binaries                 harness/bin/{tracesample,tracediff,target,...}
[OK  ] oracle workload                  oracle/bin/kvd2i_m0
[OK  ] covloop workload                 covloop/bin/kvd3
[OK  ] ptrace trace self-test           MATCH events=27 hash=368eb4d3529d923e exit_A=0 exit_B=0
[OK  ] qemu (optional, VM snapshot)     /usr/bin/qemu-system-x86_64 — QEMU emulator version 8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.20); time travel needs the patched 8.2.2 build (qemu/snapshot-time-travel.md)
[OK  ] kernel caps (advanced, optional) btf=no tracefs=no sched_ext=no kcov=no  — vDSO/RNG patches, sched_ext and eBPF need the kernel work in kernel/

doctor: READY — run `wb run --seed 7 -- ./your-binary args`

== [1/4] same seed twice -> identical trace
$ ./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /home/boxd/world-balance/.wb/runs/run-20261231-155536
rep1   exit=0   events=39   hash=4ad78059cf3542a5 events=39 exit=0
rep2   exit=0   events=39   hash=4ad78059cf3542a5 events=39 exit=0
diff  rep1 vs rep2: MATCH events=39 hash=4ad78059cf3542a5 exit_A=0 exit_B=0
RESULT: MATCH

== [2/4] inject a fault: EIO on disk ops at syscall seq 10
$ ./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
.wb/fault.seed hash=4e07f78c37fbabb8
$ ./wb seed show .wb/fault.seed
seed=1
disk.errno at=10 count=1 errno=5 ops=15

== [3/4] oracle: kvd2i_m0 (buggy) must fire atomicity; logq (clean) must stay quiet
$ ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile .wb/fault.seed --expect atomicity
bin    oracle/bin/kvd2i_m0
seed   1  plan=4e07f78c37fbabb8
exit   0
INVSTAT checks atomicity=1 durability=1 recovery_consistency=1 monotonicity=15 idempotence=1 fires atomicity=1 durability=1 recovery_consistency=0 monotonicity=0 idempotence=0
fires atomicity=1 durability=1
RESULT: PASS — expected invariant(s) fired: atomicity
$ ./wb oracle --bin oracle/bin/logq --ops oracle/seeds/lq.seed --seed 1 --forbid atomicity,durability,recovery_consistency,monotonicity,idempotence
bin    oracle/bin/logq
seed   1  plan=0afea67c08db1dd4
exit   0
INVSTAT checks atomicity=0 durability=2 recovery_consistency=3 monotonicity=11 idempotence=3 fires atomicity=0 durability=0 recovery_consistency=0 monotonicity=0 idempotence=0
fires  none
RESULT: PASS — no forbidden invariant fired

== [4/4] coverage-guided seed loop, 100 iters x 2 arms
$ ./wb covloop --iters 100 --reps 1 --arms covbh,blind --out .wb/results_seed.json
[seed] init hash=5095a5745dece7e9: 24 cov ids, bh=10c40fc5bb694f2f, violations=0; deterministic rerun OK
[seed] rep=0 arm=covbh  cov= 34 corpus= 14 behaviors=  14 viol=yes@21
[seed] rep=0 arm=blind  cov= 37 corpus=  1 behaviors=   5 viol=yes@12
wrote .wb/results_seed.json

demo: OK in 1s
```

Re-record that transcript any time with `docs/record-quickstart.sh` (plain text, no
asciinema); the checked-in copy is [`docs/quickstart-transcript.txt`](docs/quickstart-transcript.txt).
The same commands by hand, plus the per-step reading of each result:
[`skills/world-balance/SKILL.md`](skills/world-balance/SKILL.md).

To put it in **your own repo** (vendors the tool, builds it with FTLC, and optionally installs
the agent skill + CI workflow):

```sh
./wb install --into /path/to/your/repo --with-skill --with-ci
# then in that repo:
./tools/world-balance/wb doctor --build
./tools/world-balance/wb run --seed 7 -- ./path/to/your-binary args
```

The agent-facing instructions are in [`skills/world-balance/SKILL.md`](skills/world-balance/SKILL.md);
the GitHub Actions template is [`ci/world-balance.yml`](ci/world-balance.yml).
The `wb` CLI, seed parser, mutation, coverage loop and scan are C++23 compiled by FTLC into a
single binary; the ptrace tracer (`harness/`) and the kernel/bpf ABI layers stay C headers.

## What is here

| path | what it is | status / evidence |
|---|---|---|
| `seed/` | **detsim-seed v1** text event-list format: canonical form, FNV-1a hash, Python parser/mutator, C twin inside the harness | C ↔ Python hash equal; harness sanity 15/15 (`seed/REPORT.md`) |
| `harness/` | ptrace tracer `tracesample`, `tracediff`, `snapbranch`, `fasttrace` (seccomp user-notif), `speedbench`, in-process `detsim_trace.h` | same-seed MATCH, different-seed first divergence, 4/4 snapbranch, 15/15 sanity; ~68× slower than native (ptrace), fasttrace 2.2× faster than ptrace (`harness/README.md`) |
| `oracle/` | reusable 5-invariant oracle library `inv.hpp`/`inv.cpp` (atomicity, durability, recovery_consistency, monotonicity, idempotence) + `kvd2i` mutant matrix + clean `logq` workload + `wb scan` | each mutant caught by its own invariant, clean workload 0 fires over 100 random plans (`oracle/README.md`) |
| `covloop/` | coverage-guided seed exploration (`wb covloop`, C++23; seed = fault plan) + `kvd3` workload with COV sites + behavior hash + oracle | covbh 38 ids vs blind 33, ~6.5× distinct behaviors, oracle hit in every rep (`covloop/README.md`) |
| `kernel/laneA/` | kernel-side determinism: vDSO/timekeeping patch script + FTLC eBPF raw-tracepoint loader (`bpfdet.c`) + **E2 FTLC-only struct_ops sched_ext loader** (`scxraw.c`) | vDSO pinned to virtual clock on patched 6.12.99, two boots IDENTICAL; E2 raw `bpf()` struct_ops FIFO works (`kernel/laneA/DESIGN.md`) |
| `kernel/a3/` | kernel-side deterministic RNG (per-task SplitMix64 stream, global/optin scope, `/proc/<pid>/detsim_rng`) | 3 boots identical, seed change changes stream, optin scope isolates, and it is **faster** than CRNG (−24% syscall, −90% kernel `get_random_bytes`) |
| `kernel/ebpf/` | eBPF capability probes (what stock kernels allow: raw tracepoint vs fmod_ret vs struct_ops), hand-written BPF bytecode | capability table for boxd 6.18 / Ubuntu 6.8 / 6.17 (`kernel/ebpf/README.md`) |
| `kernel/a4/` | whole-guest integration: vDSO patch + seeded RNG + raw-tp clock + syscall-boundary `time()` hook + sleep-skip fmod_ret + sched_ext FIFO in one boot (`detsim_eff.c`, FTLC) | 100/100 identical hash with the full stack, each of the six ablations nondeterministic (`kernel/a4/README.md`) |
| `speed/` | SPEED lane: KVM + patched guest kernel vs ptrace/seccomp, and the **layer boundary table** (`LAYERS.md`: what we take over / forward to the real kernel / leave to hardware) | full A4 stack with `mitigations=off pti=off`: **0.62× host native** (light stack 0.39×) vs ptrace 46.5–52.4×, seccomp 23.4–26.9× (`speed/RESULTS.md`, `speed/README.md`) |
| `kernel/ebpfos/`, `docs/ebpfos-5level.md` | eBPFOS 7.1.8 finding: the `copy_table+0x8f` crash is a 5-level paging (LA57) bug in `ptview.c` `map_page()`, which walks only 4 levels; workaround boot parameter **`no5lvl`** (or `-cpu host,la57=off`), real fix `kernel/ebpfos/ptview-5level.patch` (adds the P4D level + entry checks) | validated on egress-b; unblocks the per-netns HTTP fastpath: **apache-fastpath 17.67× native (p99 6.61 → 0.141 ms)** with `no5lvl`, **17.36× (p99 5.75 → 0.116 ms)** on the patched 5-level kernel; redis-get publish/rollback ok (`docs/ebpfos-5level.md`) |
| `kernel/a2/` | round-1 sched_ext study (`detsched.bpf.c`, `scxload2.c`) | kept for provenance; E2 in `kernel/laneA` is the working loader |
| `kernel/arm64/` | **arm64 kernel route**: self-built arm64 Linux 6.12.99 + QEMU `-M virt -accel hvf` on Apple Silicon; vDSO patch, arm64 raw-tp clock (`clock_gettime` 113 + `gettimeofday` 169), kernel RNG, fmod_ret time/sleep, sched_ext (single-DSQ FIFO + SMP seeded buckets `detsched2.bpf.c`), all in one boot (`detsim_eff_arm64.c`, `workload_mt.c`, FTLC a64-linux) | A4 workload same seed **100/100 identical hash** (`ccaf76fe843c8580`, same digest as x86), seed=2 20/20 (`7324d7c671fed1c5`), 7 ablations nondeterministic; 14-thread SMP workload mode 2 **100/100** (`0b7b1e31c631ef1f`), interleaving order hash `oh` byte-identical to x86 ARM2; parity table `docs/arm64-parity.md`, port table `docs/arm64-port.md`, recipe `kernel/arm64/README.md` |
| `qemu/tree/` | snapshot-tree manager (`detsim-tree`): build a 4-node tree (boot → fork → leaf-a/leaf-b), list/show/path/replay/verify; reachable as `wb tree`. Needs the patched QEMU + treeguest initramfs | TREE handoff: 4/4 verify, `tree.json` sha256 stable across 3 builds, leaf replays MATCH (0.34/0.28 s) |
| `qemu/b/`, `qemu/b2/`, `qemu/b3/` | QEMU TCG deterministic-config work: `-icount shift=0,sleep=off,align=off`, `thread=single`, fixed RTC, no rdrand/rdseed; **snapshot/time travel patch** (`b/qemu-8.2.2-detsim-b.patch`); **device determinism** (timers/block/net/serial/kbd) | 5/5 byte-identical guest time; icount costs ~1.0–1.1× of plain TCG on normal loops; patched 8.2.2 record/replay: `savevm` mid-run then `loadvm` twice, `H_record == H0 == H1 == H2` single-vCPU; timers 2/2 with icount, block needs `blkreplay`, net needs `filter-replay`, `sleep=off`+`rr=record` drops external input (`qemu/b2/README.md`, `qemu/snapshot-time-travel.md`, `qemu/devices.md`) |
| `cluster/` | **multi-node deterministic lockstep**: single-process N-node cluster simulator (FoundationDB-style shared logical clock + seeded link model) and a socket/QMP lockstep coordinator driving real QEMU TCG guests; deterministic fault injection (`--fault-node/--fault-pct/--fault-from-ms/--fault-to-ms`); Go + Python, stdlib only | N=2, 4, 8 guest traces byte-identical across runs and equal to the in-process simulator; N=2 100 ms and N=8 1 s measurements, fault-window run identical on both sides (`cluster/README.md`) |
| `formal/` | Lean 4 proofs: effect-table semantics (same-seed determinism, linear effect handler, rollback, fork independence), detsim-seed parser/canonicaliser/FNV-1a contract (termination, bounds, C↔Python hash), five oracle invariants (definitions, checker soundness, mutant witnesses) | `make formal` green: zero `sorry`, all Lean↔Python hash cases agree (199/199 on the current corpus), clock/RNG/sched interface contracts + real-kernel differential (`formal/README.md`, `docs/oracle-invariants.md`, `docs/interface-contracts.md`) |
| `ci/world-balance.yml` | GitHub Actions template: build with FTLC, deterministic regression + oracle + short covloop | userspace only — see CI section |
| `src/wb/` → `wb` | the CLI + seed parser + mutation + coverage loop + scan, **C++23 built by FTLC, one binary**; only kernel-ABI pieces (ptrace tracer, raw BPF/struct_ops, BPF bytecode) stay C headers in `harness/` and `kernel/` | `wb doctor | build | seed | run | diff | oracle | scan | covloop | install | multi | tree` |
| `deploy/k8s/` | **Kubernetes**: `Dockerfile` (wb-runner, FTLC), pod entrypoint, Helm chart `wb-runner` (ConfigMap + Job) | `wb seed from-chaosmesh` compiles a Chaos Mesh CR (TimeChaos / NetworkChaos loss+delay / IOChaos fault) into a seed; the Job runs `wb run --repeat 2` and reports `RESULT: MATCH plan=… trace-hash=…` in the termination message; chart renders + server-side dry-run clean, entrypoint run end-to-end on egress-a (`deploy/k8s/README.md`) |
| `skills/world-balance/SKILL.md` | instructions for an agent to install and use it on its own repo | tested from a clean clone end to end |
| `docs/pilot-pcache-proto.md` | real pilot on `hu00yan/pcache-proto` (multithreaded FTLC C++ engine): 9 gaps found, first 4 fixed and re-measured (PID/TID virtualisation, virtual sleep advance, custom/lightweight oracle, covloop/CI guards) | selftest `fail: ttl expiry` → exit 0 and **MATCH** 6476 events with `--sched`; visguard 53 diffs → **MATCH**; `wb oracle --expect-exit/--expect-output` PASS; covloop refuses `cov=0` (`docs/pilot-pcache-proto.md`) |

## The seed format (why it is the backbone)

One text file drives the ptrace tracer, the in-process API and the coverage loop:

```
# detsim-seed v1 seed=1
clock.jump at=1 ms=5000
disk.errno at=10 errno=EIO ops=write,fsync count=1
net.loss at=1 pct=25
sched.pick at=3 actor=2
effect.rand at=4 value=deadbeef
```

The parser is `src/wb/seed.cpp` (C++23); `seed/detsim_seed.py` is kept only as a reference twin
whose hashes are checked equal. `hash` = FNV-1a 64 over the canonical text; the trace header carries the plan hash
(`# detsim-trace v1 seed=<n> plan=<16-hex> lane=<ptrace|inproc|seccomp_notif>`), so a trace
names the exact seed that produced it. Full grammar, canonicalisation rules and CLI are in
[`seed/SPEC.md`](seed/SPEC.md).

## Kubernetes: a Chaos Mesh experiment as a deterministic run

`wb seed from-chaosmesh` compiles a Chaos Mesh experiment (`chaos-mesh.org/v1alpha1`) into a
`detsim-seed v1` file, and `deploy/k8s/charts/wb-runner` runs it as a Job that prints the seed
hash, the trace hash and `RESULT: MATCH`:

```bash
docker build --platform linux/amd64 -f deploy/k8s/Dockerfile -t wb-runner:dev .
helm install wb-run deploy/k8s/charts/wb-runner --set-file chaos=deploy/k8s/examples/io-fault.yaml
kubectl get pod -l app.kubernetes.io/instance=wb-run \
  -o jsonpath='{.items[0].status.containerStatuses[0].state.terminated.message}'
# RESULT: MATCH plan=e651df868b6fbd44 trace-hash=caf75629bbc2ef12 repeats=2
```

The anchor that Chaos Mesh does not have — the syscall-sequence index — is the annotation
`wb.dev/at`. Anything the seed cannot express exactly (`percent != 100`, `path`, IOChaos
latency, PodChaos) is **refused** with a reason instead of being approximated; details,
including the `SYS_PTRACE` / Pod Security constraint, are in [`deploy/k8s/README.md`](deploy/k8s/README.md).

## What this can do today (measured)

- **Same-seed determinism regression** for unmodified Linux x86_64 binaries: virtual clock +
  seeded getrandom + ASLR off; two runs diff `MATCH` (`wb run`). `gettid`/`getpid` returns
  are logged as deterministic tracee ordinals in every mode (glibc calls `gettid` on every
  thread start); the virtual clock advances by the requested duration on `nanosleep` /
  `clock_nanosleep` (so TTL/expiry logic works while sleeps still complete instantly);
  multithreaded targets use `wb run --sched` (deterministic serial scheduler + follow).
- **Extensible oracle**: the five built-in invariants plus custom callbacks
  (`inv_register`/`inv_report`, up to 16 named invariants) and, for binaries without oracle
  hooks, lightweight assertions `wb oracle --expect-exit N --expect-output TEXT`
  (`--forbid-exit/--forbid-output/--args/--invariants FILE`). `wb covloop` exits non-zero
  when a target prints no `COV` lines instead of silently reporting `cov=0`.
- **First divergence** between two traces by syscall sequence (`wb diff`), with fault
  annotations (`FAULT=disk_errno`, `FAULT=net_loss`, `FAULT=virt_sleep`).
- **Fault injection** at an exact sequence point from the seed: disk errno (EIO/ENOSPC/…),
  clock jump, net loss %, net delay ms, and a cooperative serial scheduler (`sched.pick`).
- **Snapshot branch compare** (`snapbranch`): checkpoint at event N (deterministic replay),
  clean branch matches the uninterrupted path, fault branch diverges, fault branch reproduces.
- **VM snapshot + time travel** (QEMU TCG, single vCPU): with the two-patch QEMU 8.2.2 build
  (`qemu/b/qemu-8.2.2-detsim-b.patch`), a deterministic record/replay run can `savevm`
  mid-run and `loadvm` to branch: measured `H_record == H0 == H1 == H2`
  (`qemu/snapshot-time-travel.md`).
- **QEMU device determinism**: timers (TSC/HPET/acpi_pm) 2/2 identical with icount; block
  needs a `blkreplay` wrapper, network needs `filter-replay`, serial/keyboard are automatic
  under rr. Trap: `-icount shift=10,sleep=off` + `rr=record` silently drops all async
  external input — use `shift=auto` or `sleep=on` with input devices (`qemu/devices.md`).
- **Invariant oracle library** (`oracle/src/inv.hpp`): attach to any C++ workload with 4 callbacks
  and get `INVARIANT <kind>` lines + one `INVSTAT` summary; validated against 5 mutant classes
  and a clean workload with 0 false positives.
- **Coverage-guided fault-plan exploration** (`wb covloop`): seed event-list mutation, site
  coverage + behavior-hash novelty (`covbh`), violating seed saved to disk.
- **Random fault-plan scan** (`wb scan --bin BIN --ops FILE --n 150 --rng 7`): tallies which
  invariants fire per plan (C++ port of the oracle scan).
- **Faster tracer path** (`fasttrace`, seccomp user-notif, 2.2× faster than ptrace) and a
  speed benchmark (`speedbench`).
- **Formal semantics** of the seed/effect-table model in Lean 4 (determinism, rollback,
  fork independence — zero `sorry`).
- **Kernel-level determinism** (manual, needs a kernel build): vDSO forced to the virtual
  clock, deterministic `getrandom`/`/dev/urandom`/`get_random_*` from a seed, and a
  FTLC-only sched_ext FIFO loader — proven on patched Linux 6.12.99 under QEMU/KVM.
- **Deterministic QEMU TCG profile**: `-icount shift=0,sleep=off,align=off` with fixed RTC,
  single thread, `clocksource=tsc`, `nokaslr`, cpu without rdrand/rdseed = 5/5 identical.
- **Near-native KVM determinism**: with a patched 6.12.99 guest kernel (vDSO→syscall,
  seeded RNG, raw-tracepoint clock, syscall-boundary `time()` hook, sleep-skip, sched_ext
  FIFO) and `mitigations=off pti=off`, the full deterministic stack runs at **0.62× host
  native** (light stack 0.39×) — against 46.5–52.4× for ptrace and 23.4–26.9× for seccomp
  user-notif. The layer boundary (take over time/random/sched/timers/IO order; forward
  every other syscall to the real kernel; memory model stays hardware with single-vCPU
  serialisation) is in `speed/LAYERS.md`; launch template `qemu/kvm-deterministic-guest.sh`.
- **arm64 kernel determinism (Apple Silicon)**: the same stack ported to arm64 Linux 6.12.99
  running under QEMU `-M virt -accel hvf` (HVF, no TCG; boot ≈ 0.3 s, full run ≈ 0.8–1.5 s).
  The 4-thread A4 workload (`clock_gettime` + `gettimeofday` + `getrandom` + `times()`) gives
  **100/100 identical hash** for seed=1 (`ccaf76fe843c8580` — the same digest as x86) and
  20/20 for seed=2 (`7324d7c671fed1c5`); dropping any of the seven pieces (vDSO patch, eBPF
  clock, eBPF getrandom, kernel RNG, fmod_ret time, timer effect, sched_ext) makes it
  nondeterministic. A 14-thread concurrent workload (`workload_mt.c`, 168 events) with the
  SMP-safe seeded sched_ext (`detsched2.bpf.c`, 4 vCPUs) is **100/100** for seed 1
  (`0b7b1e31c631ef1f`), seeds 2–4 differ, CFS is nondeterministic, and its interleaving
  order hash `oh` is byte-identical to the x86 ARM2 numbers — the scheduler produces the
  same order on both architectures. Full parity table: [`docs/arm64-parity.md`](docs/arm64-parity.md);
  port differences: [`docs/arm64-port.md`](docs/arm64-port.md); recipe: `kernel/arm64/README.md`.

### arm64 — how to run

```sh
# 1. build the kernel (Linux arm64 box, e.g. OrbStack Ubuntu arm64; ~10 min full, ~1-2 min incremental)
#    linux-6.12.99 + kernel/arm64/src/apply_{rng,arm64_vdso,arm64_misc}_patch.py; see kernel/arm64/README.md
# 2. build the initramfs inside the arm64 Linux box (kernel/arm64/src/build_initrd.sh)
#    binaries: detsim_eff (detsim_eff_arm64.c), workload, workload_mt, scxrun, detsched.bpf.o,
#    t_clock, t_gtod, t_time — compiled with ftlc-a64-linux (scxrun links libbpf; detsched*.bpf.o clang-18 BPF)
# 3. on the Mac (QEMU 11.1.2 with hvf), from a dir holding Image + initrd.cpio.gz + run.sh:
./run.sh <seed> <mask> <scx> [rng=1] [smp=1] [mode=0] [wl=workload]
./run.sh 1 13 1 1 1 0 workload       # full stack, seed 1 -> TRACE n=96 hash=ccaf76fe843c8580
./run.sh 1 13 1 1 4 2 workload_mt    # SMP seeded sched_ext, 4 vCPUs -> 0b7b1e31c631ef1f
```

`-smp 1` is required for the plain single-DSQ FIFO (`detsched.bpf.c`, which only feeds
CPU0); use the SMP-safe `detsched2.bpf.c` (mode 0/2) for `-smp 2/4`. `./wb doctor` on an
arm64 host reports `platform` as expected for the userspace tracer and points at this route.

## Performance (measured)

KVM + patched-guest-kernel determinism vs host native (same FTLC `target bench`, 500k ops,
egress-a; details `speed/RESULTS.md`):

| arm | vs host native |
|---|---|
| **full A4 stack** with `mitigations=off pti=off` | **0.62×** — no slowdown |
| lightweight stack (mask 1) | **0.39×** |
| same full stack, default mitigations | 2.10× |
| ptrace tracer | 46.5–52.4× |
| seccomp user-notif | 23.4–26.9× |

eBPFOS 7.1.8 kernel-component layer (egress-b, AMD EPYC, nested KVM; SPEED10 + FIX) —
after the `no5lvl` workaround / `ptview-5level.patch` (`docs/ebpfos-5level.md`):

| workload | native → component | result |
|---|---|---|
| `examples/apache-fastpath` (per-netns receive fastpath), `no5lvl` | 20,485 → 361,984 serv/s | **17.67×**, p99 **6.61 → 0.141 ms**, fast-path share ≈ 1.0, byte-identical responses |
| same, patched 5-level kernel (no boot arg) | 22,621 → 392,651 serv/s | **17.36×**, p99 **5.75 → 0.116 ms** |
| syscall microbench, sleep-dominated (`nanosleep(1ms)` skipped) | 870 → 104,712 ops/s (fast_only) / 98,039 (fast_det) | **110–118×** (the 1 ms wait becomes 0) |
| syscall microbench, `fast_det` (deterministic clock/RNG/sleep/yield) | — | mix 1.24–1.42×, `getrandom` 1.67–1.68×, `clock_gettime` 1.10–1.25×, `time()` 0.93×, `sched_yield` 1.31–1.99× |
| `examples/redis-get` (kernel-cached 264 B reply) | — | publish/rollback ok (`no5lvl`); recorded speed only ~2.5× |

Determinism in the eBPFOS component layer: with the deterministic clock + SplitMix
`getrandom` + sleep/yield components published in one cgroup scope, two independent boots
produce a **byte-identical trace** (`rt=1700000000.000000000`, `mono=1000.123456789`,
same getrandom sequence); native and skip-only arms differ between boots; rollback restores
the real clock/RNG. Determinism is not an overhead here: the mix benchmark goes from 2.11 M
(bare aot kernel) to 3.23–3.70 M ops/s with the components on.

**Is 10× reachable?**

| workload | 10× reachable? | why |
|---|---|---|
| static HTTP / DNS answered in the kernel receive callback (per-netns fastpath) | **yes — 17.36–17.67× measured** | eBPFOS `apache-fastpath` after the `no5lvl` workaround / 5-level patch (was blocked by the `copy_table+0x8f` release bug, now fixed) |
| syscall microbench dominated by sleep / wait | **yes — 110–118×** | sleep/yield component returns 0 immediately (empty wait removed; deterministic L4 semantics, not the kernel doing less work) |
| Redis GET (kernel-cached small reply) | no (~2.5×) | even without the crash only ~2.4–2.5× is recorded |
| syscall microbench dominated by clock / rand / time | no (1.1–1.7×) | those syscalls are already ~80–260 ns; specialisation saves about half |
| compute-bound workload | no | the kernel hot path is not the bottleneck |

The earlier SPEED10 conclusion ("10× HTTP/Redis unmeasurable — blocked by a release bug")
is superseded: the bug's root cause is the 5-level `ptview.c` walk and the workaround/fix
above restores the HTTP 10× arm.

## What this cannot do (honest gaps)

- **Snapshot/time travel is VM-level and single-vCPU only.** Patched QEMU 8.2.2 does
  record/replay `savevm`/`loadvm` (`H_record == H0 == H1 == H2`), but it needs a self-built
  QEMU with the two patches (`qemu/b/qemu-8.2.2-detsim-b.patch`), `loadvm` must be sent
  after QMP `stop`, and it refuses `smp>1`. At the **userspace** level there is still no
  true memory snapshot: `snapbranch` is deterministic replay to event N, not a COW fork
  image or CRIU; the VM-level snapshot tree exists (`qemu/tree/detsim-tree`, `wb tree`: 4-node
  `boot → fork → leaf-a/leaf-b`, 4/4 verify, leaf replay/direct MATCH) but there is no UI and
  no userspace branch manager.
  Stock QEMU `savevm` under record/replay is still refused (`replay_can_snapshot()` false
  while async events are pending).
- **No SMP determinism.** QEMU record/replay refuses `smp>1`; the serial scheduler in
  `tracesample` is cooperative (precise only for value-checked futex waits, 50 ms watchdog
  for other blocking syscalls). Multi-threaded interleavings are recorded, not controlled:
  a multithreaded target needs `wb run --sched` (pilot finding: without it the default
  free-running mode diverges on the first uncontrolled interleaving, and even with it the
  guarantee covers value-checked futex waits, not poll/epoll/signal order).
- **Workload-owned paths outside the sandbox are the workload's responsibility.** A target
  that keeps state in an absolute path such as `/tmp/pcache-data` can still diverge between
  repetitions (pilot gap 9); `--cwd` only relocates relative paths, so the target must clean
  up or place its files inside the run directory.
- **vDSO clock reads need a patched kernel.** eBPF has no vDSO hook: on a stock kernel a
  glibc binary keeps reading real time. The kernel patch (`arch_vdso_clocksource_ok -> false`)
  works but means building Linux 6.12.99 yourself. Same for `fmod_ret` on `ktime_*` /
  `getrandom` (error-injection whitelist only has `__do_sys_ni_syscall` on stock 6.8).
- **A3 does not intercept RDRAND/RDSEED** (`arch_get_random_*`); boot with `nokaslr
  random.trust_cpu=off` for full kernel RNG determinism.
- **The userspace tracer is Linux x86_64 only** (ptrace + x86_64 syscall numbers). On macOS
  / arm64 hosts `wb` builds and the seed tooling works, but `wb run/oracle/covloop` need a
  Linux x86_64 box (egress-a / container / VM); arm64 has only the kernel-level route
  (`kernel/arm64/`). This was gap 5 of the [`pcache-proto pilot`](docs/pilot-pcache-proto.md).
- **eBPFOS 7.1.8 is an x86-64 kernel image with a 5-level paging bug.** The bundle crashes
  on any host that boots LA57 (`copy_table+0x8f` in `ptview.c`); use `no5lvl` (or the
  shipped `ptview-5level.patch`) — see `docs/ebpfos-5level.md`. The component layer is
  x86-64 only.
- **arm64 is the kernel route only; TCG/record-replay/eBPFOS are not ported.** The userspace
  `wb` tracer stays Linux x86_64 (ptrace + x86_64 syscall numbers). On arm64 the
  deterministic run is the self-built kernel under QEMU/HVF. Missing on arm64: QEMU
  TCG+`-icount` virtual time, patched-QEMU record/replay + `savevm/loadvm` (HVF has no
  icount), the eBPFOS 7.1.8 component layer (x86-64 image only) and speed numbers vs host
  native. OrbStack's own kernel has no sched_ext, so the kernel must be built (~10 min).
  Details: `docs/arm64-parity.md`.
- **Coverage is site-level in the traced path**, not full basic-block coverage: KCOV is off
  in the box kernel, FTLC has no sancov, and DynamoRIO `drcov` cannot see the ptrace-traced
  child. `kvd3` has 38 explicit `COV(id)` sites; `covloop` rewards new ids or new behavior
  hashes. The DynamoRIO path (`covloop/src/covloop.py`) exists but needs DR installed.
- **Network faulting is syscall-boundary only** (sendto/recvfrom drop/delay, deterministic
  PRNG loss); no packet-level TCP model, no bandwidth/routing.
- **Kernel pieces are build-and-boot recipes**, not one-command installs: they need the
  egress-a style box with QEMU/KVM and a 6.12.99 kernel tree (lane A/B2 results were measured
  there; scripts still carry `/home/boxd/...` paths).
- **The oracle only covers single-threaded state invariants**; it cannot detect races or
  silent corruption that leaves all four callbacks identical.
- **Tracer overhead is real**: ptrace ~68× slower than native on the 6-syscall/op workload
  (~42 µs/event); seccomp user-notif ~32× slower. Not for throughput tests.

## CI

What **can** run in GitHub Actions (no kernel changes, no KVM):

- build wb + harness + oracle + covloop with FTLC (`make`, `wb doctor --build`)
- deterministic regression: `wb run --seed 7 -- <your-binary> <args>` (single-threaded target)
- fault injection + invariant oracle (`wb oracle ... --expect atomicity`, and a clean
  workload with `--forbid ...`)
- a short coverage loop smoke (`wb covloop --iters 100 --reps 1`)
- the installed template (`ci/world-balance.yml`) has `WB_BUILD` / `WB_RUN` placeholders and
  a guard that fails until they name this repository's own target — a green run means the
  repo's own binary was built and traced (see the [`pcache-proto pilot`](docs/pilot-pcache-proto.md))
- on arm64 runners (`ubuntu-24.04-arm`, `.github/workflows/formal.yml` job `arm64`): the wb
  CLI builds with `ftlc-a64-linux` and the seed tooling runs. The FTLC download picks
  `ftlc-x64-linux` / `ftlc-a64-linux` from `uname -m`; the x86_64-only ptrace steps are
  gated with `runner.arch == 'X64'`.

What **cannot** run in hosted CI:

- anything that needs a patched kernel (lane A vDSO patch, A3 RNG patch, E2 struct_ops
  loader, `kernel/ebpf` probes, the whole `kernel/arm64` route with its self-built
  kernel + QEMU/HVF guest)
- QEMU/KVM boot determinism tests (`qemu/b2`, need KVM or a long TCG boot) and VM
  snapshot/time travel (patched QEMU 8.2.2, `qemu/snapshot-time-travel.md`)
- DynamoRIO-based coverage (`covloop/src/covloop.py`, needs DR installed)

The workflow template is [`ci/world-balance.yml`](ci/world-balance.yml); `wb install --with-ci`
copies it to `.github/workflows/world-balance.yml`. Replace the sample target with your binary.
This repo runs the same steps on its own push/PR via
[`.github/workflows/world-balance.yml`](.github/workflows/world-balance.yml), alongside
[`formal.yml`](.github/workflows/formal.yml) for `make formal`; both are green on `main`.

## Roadmap

1. **Snapshot tree / branch manager**: the VM-level snapshot + time travel now works on
   patched QEMU 8.2.2 (single vCPU, `savevm`/`loadvm`), and `qemu/tree/detsim-tree`
   builds a named 4-node tree with reproducible leaves (`wb tree`); next is many named
   snapshots / parallel exploration, and, for the userspace tracer, a real checkpoint at a
   syscall boundary (`fork()` + COW or CRIU) instead of replay.
2. **Multi-thread determinism**: extend the cooperative serial scheduler to a full
   deterministic run-queue (futex waiters, poll/epoll ready order, signal delivery), or use
   sched_ext on ≥ 6.12 with the E2 loader as the kernel-side scheduler.
3. **Basic-block coverage in the traced child**: a deterministic runtime hook (explicit
   COV sites, or a compiler-inserted coverage pass) and KCOV when the kernel supports it.
4. **Kernel pieces as installable patches**: versioned patch sets for 6.12.x (vDSO +
   timekeeping, RNG, sched_ext), with a one-shot build script and a prebuilt initramfs test.
5. **Orchestration layer**: import a failing seed from CI as a regression test fixture;
   `wb bisect` over a seed file; JUnit output for CI dashboards.
6. **Network model**: packet-level fault plans in the seed format (`net.rule` events).

## Provenance

Built from `detsim` swarm handoffs (2026-12-31). Raw evidence lives next to each component
(`harness/sanity-last.log`, `oracle/results/`, `kernel/*/results/`, `kernel/*/logs/`,
`formal/build.log`, `qemu/b2/results/`). Measurements quoted above are the lanes' own
measured numbers on `egress-a` / `egress-b` (Linux 6.18 boxd, QEMU 8.2.2), and the
userspace flow (`wb doctor/run/oracle/covloop`) is re-run from a clean clone as part of
this repo's release check.

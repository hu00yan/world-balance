# world-balance v1.0.0 (alias: haschwalth)

**Same seed, same trace. When it breaks, replay the one event that broke it.**

world-balance is a determinism testing toolkit for Linux binaries: deterministic regression,
fault injection with an invariant oracle, coverage-guided fault-plan exploration, and a
kernel-level deterministic time/RNG/scheduler stack. v1.0.0 is the first release with a
normative spec ([`docs/spec.md`](../spec.md): behaviour IDs, proof matrix, open-gap register)
and an item-by-item acceptance run ([`docs/acceptance-v1.0.md`](../acceptance-v1.0.md):
**10 PASS, 0 FAIL, 0 PARTIAL**). The CLI, seed parser, coverage loop and oracle library are
one C++23 binary built by FTLC; only kernel-ABI layers (ptrace, raw BPF/struct_ops, BPF
bytecode) stay C headers. gcc/clang are not used.

## What it does

- **Deterministic regression.** `wb run --seed 7 -- ./your-binary args` traces a binary
  under a seeded ptrace tracer twice and diffs the syscall traces (`MATCH`, or the first
  diverging event via `tracediff`). PID/TID values are tracee ordinals; virtual time advances
  on `nanosleep`/`clock_nanosleep`; multithreaded targets use `wb run --sched`.
- **detsim-seed v1.1, one seed format everywhere.** A fail-closed text event list
  (`clock.jump`, `disk.errno` with `pct=`/`path=`, `net.loss`, `net.delay`, `proc.kill`,
  `proc.pause`, `until=` windows, `sched.pick`), canonical form, FNV-1a hash, diff and
  event-level mutation. C, C++, Python and Lean agree on the canonical hash (199/199 corpus;
  grammar table shared by all parsers).
- **Fault injection + invariant oracle library.** Five reusable state invariants
  (atomicity, durability, recovery_consistency, monotonicity, idempotence) plus up to 16
  custom invariants and lightweight `--expect-exit/--expect-output` assertions. Each of five
  injected bug classes is caught by its own invariant; the clean workload fires zero over
  100 random fault plans.
- **Coverage-guided fault-plan loop.** `wb covloop` mutates seed events and keeps what adds
  coverage or behavior-hash novelty (`covbh`); exit 3 when a target prints no `COV` lines.
- **Kernel fault engine on x86_64 and arm64.** In the self-built deterministic guest kernel
  (Linux 6.12.99), FLT-1..6 fault decisions run in the kernel lane and match the ptrace
  semantics; fault-arm hashes are identical on both architectures.
- **Real Raft determinism, crash and multiverse.** `make raft-demo` runs unmodified
  `github.com/hashicorp/raft v1.7.2` with default config in three QEMU guests gated by one
  shared virtual clock: no-fault baseline 4/4, deterministic leader crash after the eighth
  command 4/4, and `savevm`/`loadvm` branch replay matching both baselines 4/4.
- **QEMU snapshot and time travel.** Two patches for QEMU 8.2.2 make mid-run `savevm`/
  `loadvm` work (`H_record == H0 == H1 == H2`); a 4-node snapshot tree (`wb tree`) builds,
  verifies and replays reproducibly.
- **Kubernetes.** `wb seed from-chaosmesh` compiles Chaos Mesh experiments into seeds;
  `DeterministicRun` CRD + namespaced operator turn a CR into a Job that reports
  `RESULT: MATCH plan=… trace-hash=… repeats=2`. Verified end to end on a real k3s cluster
  with the `wb-runner` image: `.status` `match: true, planHash: e651df868b6fbd44,
  traceHash: 487f211334a69847`; unsupported fields are refused with exit 2.
- **Proof stack.** Lean 4 (zero `sorry`; axioms only `propext`, `Quot.sound`,
  `Classical.choice`) proves the abstract effect model (determinism, suspend/resume,
  rollback, branch independence, linear effect accounting), the `EffectHandle` API, the seed
  grammar/hash, the oracle invariants, clock/RNG/scheduler contracts, fault selection,
  lockstep nodes, coverage separation, snapshots, eBPFOS contracts, cross-arch parity and the
  Chaos Mesh compiler. `formal/cbmc/` refines 10 shared C cores (238 assertions,
  `VERIFICATION SUCCESSFUL`). One real bug was caught by the CBMC gate (`proc.pause` ignoring
  the fired flag, fixed in `e3f5f59`).

## Numbers (measured)

| item | measured |
|---|---|
| acceptance | 10 PASS / 0 FAIL / 0 PARTIAL (`docs/acceptance-v1.0.md`) |
| quickstart | `./demo.sh` from a clean clone: `demo: OK in 1s` |
| harness self-check | 25 passed, 0 failed |
| determinism | A4 100/100 `ccaf76fe843c8580`; TTL 100/100 `162380f3d28e8884`; MT 100/100 `e26f6da95af64123` (order hash `37788dc3beda20f5`) — same on x86 and arm64 |
| speed | x86 KVM full stack **0.62×** host native (light 0.39×); arm64 HVF **0.61× / 0.66×**; ptrace 46.5–52.4×; seccomp 23.4–26.9×; eBPFOS HTTP fastpath 17.36–17.67× |
| QEMU | snapshot record == 3 branches; 4-node tree 4/4 verify |
| Raft 3-node | 4/4 baseline, 4/4 crash, 4/4 multiverse branches |
| Kubernetes | real operator e2e `RESULT: MATCH plan=e651df868b6fbd44 trace-hash=487f211334a69847 repeats=2` |

## What is not claimed

- **Not a theorem**: the concrete kernel, eBPF and QEMU implementations. BPF bytecode bodies
  are not refined; the Lean contracts bind the decisions they call. A4/TTL/MT 100/100 runs,
  ablations, QEMU snapshots, the Raft demo, the Kubernetes e2e and all speed numbers are
  measured-only.
- **No general SMP determinism**: QEMU record/replay refuses `smp>1`; the ptrace serial
  scheduler is cooperative (precise for value-checked futex waits, 50 ms watchdog otherwise).
  The deterministic single-queue scheduler is not a general SMP SMT scheduler.
- **No userspace memory snapshot**: `snapbranch` is deterministic replay to event N, not a
  COW/CRIU image. VM snapshots need the patched single-vCPU QEMU 8.2.2.
- **vDSO clock reads need a patched kernel**; eBPF cannot hook vDSO. A3 does not intercept
  RDRAND/RDSEED (`nokaslr random.trust_cpu=off`).
- **Traced-path coverage is site-level** (explicit `COV(id)` sites), not basic-block coverage.
- **Network faulting is syscall-boundary only** (drop/delay), not a packet-level TCP model.
- **The kernel fault engine has boundaries**: `path=` glob refused, `proc.kill`/`proc.pause`
  actor 0 only, ≤32 events, no negative clock jump; the kernel pieces are build-and-boot
  recipes, not one-command installs.
- **arm64 is the kernel route only**: QEMU TCG/icount, patched-QEMU snapshots and the eBPFOS
  component layer are not ported.
- **Open proof obligations** are tracked in `docs/spec.md` §4.3 (N-1 residual, N-4, N-5, N-7,
  N-8, N-11); "What this cannot do" in the README matches that list.
- **CI is off**: GitHub Actions is disabled by the owner; the gates are local commands
  (`make formal`, `WB_REQUIRE_CBMC=1 bash formal/cbmc/run.sh`, `./demo.sh`,
  `harness/tests/sanity.sh`, `make raft-demo`) and no CI status is used as evidence.

## How to use

```sh
git clone https://github.com/hu00yan/world-balance && cd world-balance
./demo.sh                                    # build + doctor + MATCH + oracle + covloop

./wb install --into /path/to/your/repo --with-skill --with-ci
cd /path/to/your/repo && ./tools/world-balance/wb doctor --build
./tools/world-balance/wb run --seed 7 -- ./your-binary args
./tools/world-balance/wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
./tools/world-balance/wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed \
    --seedfile .wb/fault.seed --expect atomicity
./tools/world-balance/wb covloop --iters 300 --reps 1 --arms covbh,blind
make raft-demo                              # 3-node real Raft, crash + multiverse
```

`skills/world-balance/SKILL.md` has the agent-facing steps, prerequisites, failure triage and
exit-code contract; `docs/spec.md` and `docs/acceptance-v1.0.md` are the contract and the
acceptance record; `docs/release/release-notes-v1.0.0.md` lists everything new since v0.1.0.
Repository: https://github.com/hu00yan/world-balance (private for now).

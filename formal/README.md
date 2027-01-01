# detsim FORM — machine-checked semantics of the deterministic effect model (Lean 4)

Status 2026-12-31: **complete, `lake build` green with zero `sorry`**; all theorems depend only on
Lean's standard axioms (`propext`, `Quot.sound`) or none — see `build.log`.

Files:
- `Detsim.lean` — the model and all proofs (~520 lines, core Lean 4 only, no mathlib).
- `Axioms.lean` — `#print axioms` audit for every headline theorem.
- `build.log` — `lake build` + axiom audit output.
- `lakefile.toml`, `lean-toolchain` — toolchain `leanprover/lean4:v4.36.0`, no dependencies.

## The model (`Detsim.lean`)

| concept | formal object |
|---|---|
| effect point (kernel boundary) | `Eff` (`sys op`, `tick`, `sched`), requested by `Core.req : S → Option Eff`; the state changes only through `Core.adv : S → Eff → Ans → S` |
| seed / world | `Oracle := Nat → Ans`: the answer at effect index `i` |
| branch configuration | `Cfg S := { st : S, tbl : List Ans }` — `tbl` is the **effect table**, `tbl.length` is the index of the next effect point |
| one effect point (live) | `stepO c O σ`: if halted, stutter; else read `a := O σ.tbl.length`, `st := adv … a`, append `a` to `tbl` |
| suspend / resume | partial runs: `runO c O n σ` is `n` steps; `runO_add` proves stopping after `n`, resuming for `d`, equals the uninterrupted `n+d` run |
| replay from the table | `stepT c T σ` / `runT c T n σ`: identical, but reads answer `T[tbl.length]?` from a recorded table (`none` = blocked) |
| snapshot | `Snap S := { st, tblLen }`, `capture σ` |
| rollback | `restore snap σ := { st := snap.st, tbl := σ.tbl.take snap.tblLen }` — restores the state **and truncates the effect table** |
| fork (COW) | `fork` = a snapshot value `σ` duplicated into two independent branches `Two S := { b0, b1 }` (pure value semantics = copy-on-write) |

## Proved theorems

| theorem | statement (informal) |
|---|---|
| `runO_add` | **suspend/resume composability**: `runO (n+d) σ = runO d (runO n σ)` — pausing and resuming never changes the terminal state |
| `runO_agree` | **same-seed determinism**: two oracles agreeing on every index a run can reach produce the same run (`runO O₂ n σ = runO O₁ n σ`) |
| `runO_tblSpec` | **no answer reused, none skipped**: every table entry equals `O i` at its own index |
| `effCount_len` | **linear exactly-once accounting**: `(runO n σ).tbl.length = σ.tbl.length + effCount n σ`, i.e. each effect point consumes exactly one fresh index (halting consumes none) |
| `runT_replay` | **replay determinism**: feeding the table recorded by an oracle run back into the table interpreter reproduces the same configurations |
| `rollback_runO` | **rollback restores exactly**: `restore (capture σ₀) (runO O n σ₀) = σ₀` (state and table) |
| `rollback_tbl_len`, `rollback_drops_discarded` | rollback truncates the table to the snapshot length; slots past the snapshot read `none` — discarded answers are gone |
| `rollback_no_leak` | **rollback leaks nothing**: `runO O' m (restore (capture σ₀) (runO O n σ₀)) = runO O' m σ₀` — the future of the restored branch is the snapshot's future, for any oracle `O'` |
| `fork_independent` | **COW fork branches do not pollute each other**: from a snapshot `{b0 := σ, b1 := σ}`, branch trajectories equal their solo runs `⟨runO O₀ n σ, runO O₁ m σ⟩` for any oracles |
| `fork_commute`, `fork_twins` | interleaving the two branches commutes; with the same seed both twins stay equal |
| `Demo.*` | executable sanity check on a two-effect counter machine, plus **two bug witnesses** showing the theorems are not vacuous: a fork sharing one global effect table gives branch 1 the wrong answer `(1,2)` instead of `(1,1)`; a rollback that restores state but forgets to truncate the table lands at `(2,10)` instead of `(2,4)` |

Mapping to the brief's three required properties:
1. 同 seed 确定性 → `runO_agree`, `runO_add`, `runT_replay`.
2. 线性 effect handler 恰好一次（回滚不泄漏副作用） → `effCount_len`, `runO_tblSpec`, `rollback_runO`, `rollback_tbl_len`, `rollback_drops_discarded`, `rollback_no_leak`.
3. fork 分支互不污染 → `fork_independent`, `fork_commute`, `fork_twins`.

## What the model does *not* claim

- `S` is abstract: `Core` is a transition interface, so "memory restored" is stated as
  `restore` returning the exact snapshot configuration, not as a proof about the concrete C
  snapshot code of the harness.
- The effect handler is "linear" in the accounting sense (strictly increasing index,
  exact length accounting, rollback truncation), not as a type-system (affine/one-shot) proof.
- Only the single-machine effect semantics is modelled (suspend as partial runs, not a
  scheduler policy); interleaving of real threads inside a branch is outside this model.

## Repro

```bash
cd ~/.capy/artifacts/captain-captain/handoffs/detsim/FORM
lake build                 # compiles Detsim.lean (Lean 4 v4.36.0, offline, no mathlib)
lake env lean Axioms.lean  # axiom audit: no sorryAx, only propext / Quot.sound
```

---

# Seed: parser, canonicaliser and hash contract (Lean 4)

Added 2026-12-31. `Seed.lean` formalises the detsim-seed v1 front end shared
by `seed/detsim_seed.py` (Python) and `harness/src/detsim_ptrace.c` /
`detsim_trace.h` (C). Everything is proved against the Lean kernel (no
`sorry`; axioms are Lean's standard `propext`, `Quot.sound`,
`Classical.choice` — see `Axioms.lean`).

| theorem | statement (informal) |
|---|---|
| `fnv1a_toNat` | **hash = Python formula**: the `UInt64` (C `unsigned long long`) FNV-1a fold equals the Python `((h ^ b) * PRIME) & MASK64` `Nat` computation |
| `fnv_chunks_eq` | **chunked = whole**: hashing header/line/newline as separate chunks (C) equals hashing their concatenation (Python) |
| `cSort_eq_pySort` | **sort agreement**: the C insertion sort over `(at, canon line)` returns the same order as Python `sorted()` (`mergeSort`) — same canonical text in both twins |
| `pyCanon_perm` | **order independence**: permuting the events does not change the canonical order (hence not the hash) |
| `seedHashC_eq` | **C hash = Python hash**: the C chunked hash equals the Python single-buffer hash over the canonical text |
| `parseLines_total` | **parsing terminates**: `parseLines` is structural recursion on the line list, total for every input |
| `tokenAt_some_lt` | **no out-of-bounds token read**: any token returned by the guarded lookup exists in the token list |
| `cTokensOf_len`, `cParse_events_len` | **C buffer contracts**: at most 16 tokens per line (`char *tok[16]`) and at most 128 events (`DS_MAX_PLAN = 128`) |
| `snprintfWrite_lt`, `canonLine_fits_160` | **line buffer fits**: `snprintf` truncation is bounded by `cap`; for in-range fields (op ≤ 39, value ≤ 63, decimal fields ≤ 20 chars) the 160-byte canonical line is never truncated |

**Executable bridge.** `SeedMain.lean` builds `seedhash hash|show FILE` from
the same Lean model. `diff_seed_hash.py` compares it against
`seed/detsim_seed.py` (both canonical text and hash) on every text seed in
the repo plus 150 mutated and 40 legacy `frombytes` seeds — currently
**199 agree, 0 mismatch**.

**Caveats.** The C twin's canonical line writers are modelled by the shared
`Event.canonLine` function (both are `snprintf` with the same format string);
the C side of that equality is covered by the differential test in the
harness (`harness/tests/sanity.sh` test 7/7c) rather than by a C-level proof.
Negative numeric fields are outside the seed contract (`parseNum?` returns
`none`). The default seed when no `seed=` is present is `0` in both
implementations (the one exception is the `SPEC.md` text saying 1 — the code
in both twins is authoritative).

# Oracle: five invariants formalised (Lean 4)

Added 2026-12-31. `Oracle.lean` defines the five invariants of
`oracle/src/inv.cpp` as predicates on `(before, action, after)` observations
(`Atomicity`, `Durability`, `RecoveryConsistency`, `Monotonicity`,
`Idempotence`), defines the Boolean checker each compiles to
(`check*`), and proves `check* = true ↔ invariant` for each
(`checkAtomicity_iff`, `checkDurability_iff`,
`checkRecoveryConsistency_iff`, `checkMonotonicity_iff`,
`checkIdempotence_iff`). `witnesses_all` proves one firing witness per
mutant class plus a clean pass, so none of the definitions is vacuous.
`replay_matches_live`, `recovery_deterministic` and
`recoverByReplay_idempotent` link recovery/durability to the deterministic
replay semantics in `Detsim.lean`. The invariant ↔ `inv.cpp` line-by-line
mapping is in [`docs/oracle-invariants.md`](../docs/oracle-invariants.md).

# Verify / CI

```sh
make formal                    # repo root
cd formal && bash verify.sh    # or directly
```

`verify.sh` runs `lake build` (all three libraries + `seedhash` +
`oracle-verify`), prints the axiom audit and fails on `sorryAx`, runs the
oracle witnesses, and runs the Lean↔Python differential. The GitHub Actions
workflow `.github/workflows/formal.yml` runs the same script on every push
and pull request with the pinned toolchain from `lean-toolchain`.

Files added: `Seed.lean`, `SeedMain.lean`, `Oracle.lean`, `OracleCore.lean`, `OracleMain.lean`,
`diff_seed_hash.py`, `verify.sh`; `lakefile.toml` builds `Detsim`, `Seed`,
`Oracle`, `seedhash`, `oracle-verify`.

---

# Interface contracts: clock / random / scheduler (Lean 4)

Added 2026-12-31. For every nondeterministic API world-balance replaces,
`Clock.lean`, `Rand.lean` and `Sched.lean` state a **semantic contract**, prove
the substitute implementation satisfies it, and prove the real implementation
(modelled as an arbitrary oracle satisfying the same contract) is
interchangeable at contract level:

- **`Clock.lean`** — `ClockContract` (valid timespec, per-id monotone, step
  bound, granularity, epoch floor, realtime ≥ monotonic);
  `vclock_contract` proves the virtual clock (`vclock seed n =
  1700000000 + (seed*1e6+n)/1000` s, `…%1000 * 1e6` ns; `vtime` hook) meets
  it with `epoch=1700000000, gran=maxStep=1ms`; `vclock_valid`,
  `vclock_strictMono`, `vclock_step_exact`, `vclock_granularity`,
  `vclock_epoch`, `vtime_eq_vclock_sec`, `real_and_virtual_same_contract`.
- **`Rand.lean`** — `RandContract` (length exactly `len`, deterministic
  replay) plus `ObserverAdmissible` (every word of the right length is
  admissible — values arbitrary for the observer); `fill_length` proves the
  per-task SplitMix64 fill returns exactly `len` bytes for every length;
  `fill_ctr_strict` counter freshness; `vrand_contract`; repeats allowed.
- **`Sched.lean`** — FIFO model: `enqueue_mem` / `dispatch_preserves_pending`
  (no lost wakeup), `fifo_no_starvation` / `fifo_position_dispatched` (every
  runnable task scheduled; position `k` runs at tick `k+1`),
  `fifo_enqueue_order` / `fifo_seed_independent` / `fifo_deterministic`
  (same seed → same order; FIFO order = enqueue order).

Seed code-level refinement: `SeedCore.lean` defines the Lean bridge for the
shared C canonicalisation/hash core `seed/seed_core.h` (`coreCanonLine_refines`,
`coreSort_refines`, `coreHash_refines`); `formal/cbmc/seed_core_refinement.cpp`
(+ `run.sh`) proves the actual C core's sort permutation/order and FNV hash
for all inputs, and branch-complete canonical-line cases with truncation
refusal (CBMC 8/8; the pinned `f438bc0e47053b03` hash is checked in the same
harness). The canonical formatter is a bounded manual writer, so CBMC sees
the same bytes as `wb` and the C twin without libc `snprintf`.

Snapshot tree / QEMU bridge / IO: `Snapshot.lean` models capture/restore,
savevm/loadvm roundtrip, branch replay (`branch_replay`,
`time_travel_snapshot`), snapshot fork independence and a FIFO IO queue
(`io_fifo_order`, `io_complete_deterministic`).

Per-task/fork RNG: `RngTask.lean` mirrors the kernel A3 key and fork
derivation (`taskKey`, `forkKey`) and proves `fork_parent_key`,
`fork_parent_ctr`, `fork_parent_seq`, `fork_child_key`, `fork_child_ctr_zero`,
`fork_streams_independent`, `next_ctr`, `arm64_x86_same_fill`,
`arm64_x86_fill_length`, `arm64_x86_contract`.

Custom oracle invariants: `OracleCustom.lean` models the 16-entry registry,
report counting and lightweight exact/forbid decisions; proves
`custom_report_ok`, `custom_report_fail`, `custom_register_cap`,
`custom_register_add`, `custom_register_full`, `custom_report_member`,
`custom_run_once`, `light_deterministic`, `light_expect_exit_mismatch`,
`light_forbid_exit_hit`, `light_empty_passes`,
`callback_observation_deterministic`.

Tracer decision core: `shared/trace_decide.h` holds the syscall kind table,
virtual-clock action dispatch, disk-op mask and stdio guard; the tracer calls
it for sockio/disk/vclock decisions and CBMC proves the total decision table in
`formal/cbmc/trace_refinement.cpp` (28/28). `shared/ptrace_state.h` holds
per-syscall event selection/state (clock.jump once, last-match net, first-match
disk, pause/kill windows/count) refined by
`formal/cbmc/ptrace_state_refinement.cpp` (13/13).

Fault semantics: `Fault.lean` models half-open windows (`inWindow`), seeded
percentage rolls (`pctFires`), count lifetimes (`countAllows`), first/last
active event selection (`firstActive`, `lastActive`) and proves
`inWindow_iff`, `inWindow_excludes_closed`, `pctFires_zero`, `pctFires_100`,
`countAllows_unlimited`, `countAllows_exhausted`, `countAllows_mono`,
`firstActive_is_active`, `lastActive_is_active`, `diskChoice_active`,
`netLossChoice_active`, `netDelayChoice_active`,
`per_kind_composition_deterministic`, `count_fires_once`, `countAfter_step`,
`countAfter_stops`, `fault_decisions_deterministic`. `shared/fault_core.h` is
used by `harness/src/detsim_ptrace.c` and CBMC-refined by
`formal/cbmc/fault_refinement.cpp` (14/14).

Multi-node lockstep: `Lockstep.lean` models the shared logical clock, seeded
node RNG (`nodeRandom`), seeded link delay/drop, event ordering and `run`.
Proved: `node_random_deterministic`, `link_delay_deterministic`,
`link_drop_deterministic`, `step_deterministic`, `run_same_seed`,
`run_same_seed_state`, `run_step_comm`, `run_add`, `time_travel_replay`,
`time_travel_first_step`, `deliver_after_send`, `same_seed_same_drop`.
The constants in `lockstep_vector_*` are mirrored by the Go test
`cluster/internal/node/lockstep_vectors_test.go` (RNG stream, link delay/drop
and deterministic step), so a change on either side breaks CI. `NodeModel.lean`
models the full node state machine (`init/timer/msg/stop`) with vectors
`node_vector_*`, also mirrored by the Go test.

Linear effect handle: `EffectHandle.lean` defines the handle operations behind
`src/wb/effect_handle.hpp` (`consume`, `suspend`, `fork`, `rollback`,
`capture`, `restore`) and proves their EFF-1..6 correspondence:
`handle_eff1_consume_some`/`none`, `handle_eff5_index_fresh`,
`handle_eff2_suspend_resume`, `handle_eff3_rollback_tbl`/`len`/`no_leak`,
`handle_eff4_fork_twins`/`branch_table`, `handle_eff5_linear_step`,
`handle_eff5_rollback_discards`, `handle_eff6_restore_capture`/`capture_restore`
and `handle_stepO_agree`.

eBPFOS component contracts: `Ebpfos.lean` models a scope state (in-scope +
installed), install/rollback, and the visible clock/RNG/sleep surfaces. It
proves `install_idempotent`, `rollback_active_false`,
`clock_installed_is_virtual`, `rng_installed_is_virtual`,
`sleep_installed_advances`, `sleepAbs_installed_reaches`,
`rollback_visible_equivalence`, `rollback_after_install_equivalence`,
`outside_scope_native`, and shows the eBPFOS clock/RNG reuse the kernel
contracts directly (`ebpfos_clock_contract`, `ebpfos_rng_contract`,
`ebpfos_same_clock_and_rng_contracts`); sleep is the kernel `VOp.sleepRel`
(`ebpfos_sleep_matches_kernel_op`).

The scheduler/wait component has the same contract treatment (N-12
remainder): `SchedContract` in `Sched.lean` is the shared predicate
(`no_loss`, `seed_deterministic`, `replay_deterministic`) satisfied by the
kernel FIFO policy (`runFIFO_sched_contract`) and the seeded-bucket policy
(`bucketRun_sched_contract`). In `Ebpfos.lean` the component precondition is
`SchedPrecondition st` (`active = inScope ∧ installed`,
`sched_precondition_iff`); visible effects are the deterministic dispatch
order (`sched_installed_uses_deterministic`, equals the kernel policy via
`sched_installed_order_eq_kernel`), `sched_yield` returning 0
(`sched_installed_yield_zero`) and `select_task_rq_fair` returning CPU 0
(`sched_installed_select_cpu_zero`); outside the scope it is native
(`sched_not_installed_native`, `sched_outside_scope_native`); rollback
restores the native values and order (`sched_rollback_eq_native`,
`sched_rollback_after_install_eq_native`). `ebpfos_sched_contract`,
`kernel_sched_contract` and `ebpfos_same_sched_contract_as_kernel` prove both
routes are instances of the *same* `SchedContract` with identical order.

Clock/timer extension: `Clock.lean` adds `VOp` (tick, clock.jump, net.delay,
relative/absolute sleep-skip), `dueStep` and `windowActive`.
`VOp.apply_mono`/`runOps_mono`, `clockJump_advances`, `netDelay_advances`,
`sleepRel_advances`, `sleepAbs_reaches_deadline`, `dueStep_reaches`,
`dueStep_minimal`, `ttl_expires_within_600`, `ttl_dueStep_600`,
`windowActive_iff` and `TimerBefore_total` are proved. The C implementation
`shared/vclock_core.h` (called by `harness/src/detsim_ptrace.c` and
`kernel/a4/src/workload_ttl.c`) is refined by
`formal/cbmc/timer_refinement.cpp` (CBMC 17/17, concrete cases). `wb` and `detsim_trace.h` both call this core.

Code-level refinement: `OracleCore.lean` mirrors the pure decisions of
`oracle/src/inv_core.hpp` and proves each fires iff the corresponding
`Oracle.lean` invariant fails (`cFireAtomicity_refines`, `cFireDurability_refines`,
`cFireRecovery_refines`, `cFireMonotonicity_refines`,
`cFireIdempotence_refines`); `formal/cbmc/` proves the C++ implementation's
violation counters equal those decisions for all inputs (CBMC, 7/7 assertions).

Differential test: `diff/probe.c` (FTLC-built) runs a fixed real-API call
sequence (clock_gettime monotonic/realtime, time, getrandom/getentropy lengths
1..33, 4-thread liveness) and prints JSON; `ContractSim.lean` (`contractsim`)
emits the same schema from the Lean models; `diff/semantic_diff.py` checks both
arms against the contracts and compares the observable semantics. `verify.sh`
runs it after the Lean build.

Mapping to source: `kernel/a4/src/detsim_eff.c` (clock/time hook),
`kernel/a3/src/apply_rng_patch.py` (SplitMix64 per-task stream),
`kernel/a2/src/detsched.bpf.c` + `kernel/laneA/src/fifo.bpf.c` (FIFO). Full
contract tables and gaps: [`docs/interface-contracts.md`](../docs/interface-contracts.md).


# Chaos Mesh compiler: totality + refinement (N-13)

Added 2027-01-01. `wb seed from-chaosmesh` compiles a Chaos Mesh CR
(`chaos-mesh.org/v1alpha1`) into a detsim-seed v1 file, or refuses it explicitly.
`formal/ChaosMesh.lean` models the **decision function** (parsed CR → one
canonical event | explicit `Refusal`), and `formal/ChaosVectors.lean` refines
the real C++ decision path on generated CRs.

| theorem | statement (informal) |
|---|---|
| `compile_outcome` | **totality**: every parsed CR either compiles or returns an explicit `Refusal` |
| `refusal_reason_nonempty` | every refusal carries a non-empty reason string |
| `compile_emit_wellformed` | every emitted event is a well-formed canonical seed event (known op, pct 0..100, ops ≥ 1, no whitespace path, kill signal 9/15, ...) |
| `compile_emits_single` | a compiled seed carries exactly one canonical event |
| `time_emit_mapping` / `net_emit_mapping` / `io_emit_mapping` / `pod_emit_mapping` | **supported fields map exactly**: the emitted event fields are exactly the parsed CR fields (`clock.jump.ms = parse(timeOffset)`, `net.loss.pct = spec.loss.loss`, IOChaos errno/ops/pct/path, PodChaos signal from gracePeriod, ...) |
| `time_emits_of_valid` | the supported TimeChaos input always compiles (never spuriously refused) |
| `io_unsupported_action_refused`, `io_latency_refused`, `io_attrOverride_refused`, `io_mistake_refused` | unsupported IOChaos actions refuse |
| `io_missing_errno_refused`, `io_zero_errno_refused`, `io_bad_errno_refused` | bad errno refuses |
| `io_methods_not_list_refused`, `io_methods_unsupported_refused` | methods not a list / unsupported-only methods refuse |
| `io_percent_zero_refused`, `io_percent_range_refused`, `io_path_whitespace_refused` | percent 0 / out of range and whitespace paths refuse |
| `net_unsupported_action_refused` + `net_partition_refused`, `net_duplicate_refused`, `net_corrupt_refused`, `net_bandwidth_refused` | NetworkChaos non-loss/delay actions refuse |
| `net_loss_missing_refused`, `net_loss_bad_pct_refused`, `net_loss_range_refused` | loss without a 0..100 percentage refuses |
| `net_delay_missing_refused`, `net_delay_bad_latency_refused` | delay without a parseable latency refuses |
| `pod_unsupported_action_refused` | unsupported PodChaos actions refuse |
| `time_bad_offset_refused`, `time_zero_offset_refused` | missing/zero/non-parseable timeOffset refuses |
| `unknown_kind_refused` | any kind outside the four supported ones refuses |
| `compileTime_duration_noted`, `compilePod_duration_noted` | dropped wall-clock `duration` is always recorded in the notes (no silent approximation) |
| `chaos_vectors_ok` | `checkVectors chaosVectorsData = true` by `native_decide`: the Lean model matches the real `wb` outcome (compiled hash or exact refusal message) on all 141 generated vectors |

**Refinement vectors.** `formal/gen_chaosmesh_vectors.py` generates 141 CRs
covering all four kinds, annotation shapes, invalid/missing fields and every
documented refusal class, writes each YAML, runs the FTLC-built
`wb seed from-chaosmesh` and records the outcome (`ok` + canonical hash, or
`refused` + exact message) as `formal/chaosmesh_vectors.txt`. `ChaosVectors.lean`
embeds that table and proves `checkVectors chaosVectorsData = true` by
`native_decide`. The world-balance CI job re-runs the generator with `--check`
against the freshly built `wb`, so drift in the C++ decision path fails CI as
well as the Lean build. (The YAML-subset reader itself is a total parser that
returns a tree plus an optional error; any error exits 2 before the decision
function runs, so the decision model starts at the parsed CR and still covers
the top-level shape checks: missing kind/spec, bad `wb.dev/*` annotations,
unknown kind.)

Note on the v1.1 semantics: `percent: 50` now compiles to `pct=50` and a
path filter to `path=...` (seed v1.1 has both fields); percent 0 / out of range
and whitespace paths are the refusals, not `percent != 100`.
---

# Coverage-guided exploration vs blind exploration (Lean 4, COV-1..4 / N-10)

`Cov.lean` models the `wb covloop` loop (`src/wb/cmd_covloop.cpp`): a finite
deterministic mutation graph over seeds (`child : Seed -> List Seed`), a coverage
function (`cov : Seed -> List Behav`), a state `{corpus, seen}` and the frontier
`Behav \ seen`.

| object | formal model |
|---|---|
| probe | `probe w c = w.cov c` — a function of the seed only (no corpus, no history) |
| guided probe gate | `tryAccept w c st`: candidate joins the corpus iff `novelB w st.seen c` |
| one sweep (guided budget unit) | `sweep w st`: probe every child of every corpus seed |
| guided loop | `sweeps w d st` = `d` sweeps; `probeCount` counts the individual probes |
| blind loop | `blindSeen w probe k`: `cov init` plus `cov` of `k` draws from `child init` |
| depth | `Reach w d s` (d mutations from `init`), `Corpo w d s` = reachable within `d` |

## Proved

| theorem | statement (informal) |
|---|---|
| `blind_confined` | whatever probe stream blind uses (all draws from `child init`), every behaviour it ever sees lies in `blindCover w = cov init ++ (child init).flatMap cov` |
| `blind_never_reaches` | **a target outside `blindCover` is not reached by blind at any budget `k`** (it needs an unbounded budget) |
| `Reach_corpus` | after `d` sweeps every corpus seed is reachable from `init` in ≤ `d` mutations |
| `seen_corpus_bound` | after `d` sweeps every seen behaviour is covered by a seed reachable in ≤ `d+1` mutations |
| `unique_novel_visible` | a behaviour covered by exactly one seed `c`: after `j` sweeps either `c` is in the corpus or its behaviour is still unseen (invariant behind acceptance) |
| `step_enters_corpus` | that seed enters the corpus on the sweep where it first appears as a child of the corpus |
| `guided_chain_reaches` | **separation (guided side)**: a chain `ch 0 = init`, `ch (i+1) ∈ child (ch i)` with, for each step `i ≥ 1`, a witness behaviour `bh i ∈ cov (ch i)` covered by no other seed, is in the corpus after `d` sweeps |
| `guided_reaches_target` | the chain target `bh d` is in `seen` after `d` sweeps |
| `guided_probe_budget` | `d+1` sweeps cost exactly `|children (sweeps d)| + probeCount d` probes |
| `witness_*` | a concrete depth-2 world: guided sees `103` in 5 probes (2+3), `103 ∉ blindCover`, so blind never sees it at any budget (**the separation is not vacuous**) |
| `cov_probe_deterministic` | **COV-1**: `probe w c = w.cov c` — the outcome does not depend on corpus or feedback |
| `accept_feedback_pure` | **COV-1**: same `seen` ⇒ same accept decision and same updated `seen`, independent of the corpus |
| `seen_from_probes` | `(sweep w st).seen = st.seen ++ (children st).flatMap cov` — the bookkeeping is a fold over probe outcomes only |
| `emp_guided_terminal_wins` | measured data (§7): `covbh` 38 > blind 33 coverage ids in all 5 reps |
| `emp_blind_leads_shallow` | honest caveat: at iteration 10 blind is ahead (29.4 vs 26.4) |
| `emp_blind_leads_at_100` | blind still ahead at 100 (33.0 vs 32.2) |
| `emp_guided_not_below_late` | from iteration 200 onward guided ≥ blind at every recorded mark |
| `emp_guided_terminal_traj` | at 2000 iterations guided 37.0 vs blind 33.0 |
| `emp_behaviours_more` | distinct behaviours: `covbh` 12+11+14+13+15 = 65 vs blind 5×2.0 (≥ 6×) |

`diff_cov_table.py` re-parses `covloop/README.md` §6–7 and fails if the literals in
`Cov.lean` drift from the recorded measurements.

## What is *not* proved (honest scope)

- **Blind's "≥ B probes" is qualitative, not a numeric lower bound.** The theorem
  says: for a target outside `blindCover`, blind needs *every* budget (never
  reaches). There is no probabilistic bound of the form "blind hits with
  probability ≤ …" — that would need a measure over the rng stream and is not
  formalised.
- **"Guided reaches within k steps" is a sweep bound, not a random-draw bound.**
  The guided loop is modelled in sweep normal form (each sweep probes every child
  of the current corpus). The real loop draws one random corpus seed and one
  random mutation per probe, so the theorem applies only under the explicit
  hypothesis that the probe stream is fair/exhaustive. Empirical sampling noise is
  not modelled.
- **The chain hypotheses are strong and explicit**: every step must carry a
  witness behaviour covered by *no other seed*. A target whose depth-`d` path
  shares behaviours with shallower seeds is not covered by the theorem (and the
  measured shallow-depth advantage of blind is exactly that case).
- **Finiteness / termination** of the loop (frontier shrinking to a fixed point)
  is not proved; `sweep_*_mono` only gives monotonicity of corpus and seen.
- The model is the mutation graph abstraction: it does not model the actual
  mutation operator, the seed serialisation, or the rng draws of
  `src/wb/cmd_covloop.cpp`; those are covered by the existing COV-1..4 code and
  tests, not by this model.

---

# Seeded bucket scheduler and wait queue (Lean 4, SCH-2 / SCH-3 / N-6)

`SchedBucket.lean` extends the FIFO proof in `Sched.lean` to the two scheduler
pieces that were measured-only:

**SCH-2 seeded bucket round-robin** (`kernel/arm64/src/detsched2.bpf.c` mode 2):
tasks go to bucket `hash(seed, comm) & 3`, dispatch serves the next nonempty
bucket from a rotating cursor. Model: `BState { buckets : List (Nat × List Task),
dispatched }`, buckets ordered from the cursor; `dispatch` scans the list,
skips empty buckets, pops the head of the first nonempty queue and rotates that
bucket to the tail; `runD` = n dispatches; `bucketRun h seed ts` = enqueue `ts`
then `ts.length` dispatches; `bucketOf h seed t = h seed t % 4`.

| theorem | statement (informal) |
|---|---|
| `serveAux_perm` | a successful serve pops exactly one queued task; the remainder is a permutation of the queued tasks (plus the skipped buckets) |
| `serveAux_total` | task-count accounting: popped + remaining = queued |
| `dispatch_progress` | while a task is queued, a dispatch pops exactly one task and `qlen` drops by one |
| `dispatch_preserves`, `runD_preserves` | no lost task: every queued/dispatched task stays queued or dispatched |
| `dispatch_empty`, `runD_empty` | an empty queue is absorbing |
| `enqAll_qlen`, `enqAll_mem`, `enqAll_preserve` | every arrival is queued in its seeded bucket and the queued count grows by the arrival count |
| `bucket_deterministic`, `bucketOf_seed_deterministic` | **SCH-2 determinism**: the dispatch order and the bucket assignment are pure functions of `(seed, arrival sequence)` — no clock / CPU id enters |
| `seed_changes_buckets`, `seed_changes_order` | the seed is a real input: on the model hash two seeds give a different bucket and a different dispatch order (`decide`) |
| `drain_zero` | `qlen s` dispatches empty the queue (well-founded on `qlen`) |
| `bucket_no_starvation`, `bucket_dispatches_all` | **no starvation**: after `ts.length` dispatches `qlen = 0` and every arrival is in the history |
| `dispatch_head` | if the head bucket is nonempty, dispatch pops its head and rotates it to the tail (cursor = served bucket + 1, as `cfg[2] = (b+1) & 3`) |
| `four_buckets_served_in_cycle` | with all four buckets nonempty, 4 dispatches serve the four buckets once each in cyclic order (`decide` on a concrete state) |

**SCH-3 wait queue**: `WaitQueue { waiters }`, `park` appends at the tail,
`wake n` returns the FIFO prefix. Proved: `wake_prefix` (woken list = `take n`,
remaining = `drop n`), `wake_deterministic` (the wake sequence is a pure function
of the queue and `n` — same seed ⇒ same wake-up sequence), `wake_all_eq` /
`parkAll_waiters` / `park_then_wake` (parking N tasks then waking all returns
them in arrival order), `wake_partition` (no waiter is lost by a partial wake:
`woke++waiting = all`).

**What is *not* proved (honest scope)**
- The model is the DSQ bucket abstraction; the BPF program body
  (`task_prio` FNV fold, `scx_bpf_dispatch`/`consume`) is not refined — the model
  hash `seedHash` stands in for the kernel's `task_prio`.
- The 4-vCPU SMP interplay / real preemption and the "100/100 digest" measurement
  are not modelled: `select_cpu→0` and `SCX_SLICE_INF` make the scheduler serial,
  and the model only covers the serial DSQ order.
- `sched.pick` forcing (the userspace `wb run --sched` cursor in
  `serial_pick`) is **not** modelled here; SCH-3's userspace round-robin
  fairness remains open (a follow-up, not a claim of this file).
- No claims about futex wake races (waiter parked concurrently with a wake).

---

# Userspace `sched.pick` cursor + `task_prio` fold (Lean 4, SCH-3; N-6 tail)

`SchedPick.lean` closes the two tails left open by `SchedBucket.lean`.

**SCH-3 userspace pick** (`serial_pick` in `harness/src/detsim_ptrace.c`): the
ready ordinals are kept strictly ascending; `pickRR last s` is the smallest
ready ordinal `> last` (head of `s.dropWhile (· ≤ last)`), else the smallest
(`s.head?`); `pickF forced last s` returns the `sched.pick` forced actor when it
is ready and otherwise falls through. `rrRot last s` is the circular rotation
started after the cursor; `pickSeq s k last` = `k` picks.

| theorem | statement (informal) |
|---|---|
| `pickRR_none_iff_empty`, `pickRR_some_mem` | pick returns `none` iff nothing is ready; a pick is a ready ordinal |
| `pickRR_eq_rotation_head` | the pick is the head of the circular rotation after the cursor |
| `rrRot_succ` | rotation successor: with `m` the head, the next rotation is the previous one left-shifted by one (`tail ++ [m]`) |
| `rrRot_perm`, `rrRot_length` | the rotation is a permutation of the ready list, same length |
| `pickSeq_eq_take` | after `k ≤ length` picks the picked sequence is the rotation prefix (`decide`-free induction) |
| `rr_fair` | **cursor round-robin fairness**: `s.length` picks visit the ready set in rotation order |
| `rr_fair_covers` | every ready ordinal is picked within `s.length` picks (no starvation of the cursor) |
| `pickF_forced`, `pickF_falls_through`, `pickF_some_mem` | `sched.pick at= actor=` forces that actor when ready; an unavailable actor falls through to round-robin |
| `pickRR_deterministic` | same ready list + cursor → same pick |
| `rr_trace_example`, `rr_trace_wrap` | concrete traces: `{1,2,3}` cursor 0 → `[1,2,3,1]`; cursor 2 → `[3,1,2,3,1]` (`decide`) |

**SCH-2 `task_prio` refinement**: `fnvFold`/`taskPrio` are the kernel fold
(`0x14650fb0739d0383 ^ seed`, 16-byte comm, prime `1099511628211`, then
`h ^= h >> 33; h *= 0xff51afd7ed558ccd; h ^= h >> 33`) in `UInt64`; `prioBucket
= taskPrio & 3`. Five pinned vectors and three bucket vectors
(`taskPrio_vec_*`, `prioBucket_vec_*`) are proved by `decide`, and
`diff_task_prio.py` reads the constants out of `kernel/arm64/src/detsched2.bpf.c`
and recomputes the values in Python, failing CI if the C source or the Lean
literals drift (run from `verify.sh`).

**What is *not* proved:** the model assumes the ready list is strictly ascending
(the tracer assigns 1-based ordinals in creation order) — a renumbering change
would need the sorting hypothesis re-checked; the C `serial_pick` loop itself is
not refined (the model is the rule it implements); parking/wakeup of tracees and
the real futex boundary are covered by `SchedBucket.lean`'s wait-queue model, not
here; `sched.pick` events are treated as an external `forced` argument.


# Cross-architecture parity: x86_64 ↔ arm64 (N-3)

Added 2027-01-01. `formal/ArchParity.lean` puts both kernel routes' clock,
RNG and scheduler wrappers into Lean and proves they present the same
visible semantics. The equality is at the **visible-value layer**: for the
same seed and virtual tick `n`, the value a hooked syscall writes/returns and
the dispatch order are identical. Register offsets, vDSO mechanisms and
syscall numbers are implementation detail and explicitly not part of the
claim.

| theorem | statement (informal) |
|---|---|
| `hook_nr_x86_ne_arm64` | every hooked syscall number differs between x86_64 and arm64 (228/113, 96/169, 318/278, 230/115, 35/101; time 201 vs times 153) and that difference is not observable |
| `time_surface_target_differs`, `time_surface_not_covered` | the excluded `time`/`times` surface is a different kernel entry (`__x64_sys_time` vs `__arm64_sys_times`) and is outside the claim |
| `clock_gettime_x86_eq_arm64`, `gettimeofday_x86_eq_arm64`, `timeval_of_vclock` | the clock wrappers return identical `timespec`/`timeval` values (both derive from the same virtual clock) |
| `cross_arch_clock_contract`, `cross_arch_clock_contract_transfer` | both architecture clock wrappers satisfy `ClockContract` (via `vclock_contract`) and are interchangeable at contract level |
| `sleep_advance_x86_eq_arm64`, `sleep_advance_mono`, `sleep_100ms_both` | relative/absolute sleep-skip ticks are identical on both routes, never go backwards, and a 100 ms relative sleep advances exactly 100 ticks |
| `getrandom_x86_eq_arm64`, `cross_arch_rng_contract`, `cross_arch_task_rng`, `cross_arch_rng_observer` | both RNG wrappers and per-task fills produce identical bytes and satisfy `RandContract` |
| `sched_order_x86_eq_arm64`, `fifo_order_both`, `bucket_order_same_seed_both`, `sched_order_deterministic_both` | FIFO and seeded-bucket dispatch orders are identical on both architectures; FIFO orders equal the enqueue order, bucket order depends only on `(seed, enqueue)` |
| `covered_hooks_equal` | every hook with `coveredByClaim h = true` has a proved visible-value equality (`clock_gettime`, `gettimeofday`, `getrandom`, `clock_nanosleep`, `nanosleep`) |
| `cross_arch_visible_equality` | **summary**: same seed/state gives equal clock, RNG, sleep advance and scheduler order on x86_64 and arm64; `time`/`times` excluded |
| `clock_values_seed1`, `gtod_value_seed1` | concrete PREC0 values (`mono=1700001000.001`, `gtod=...003`) match on both architectures |

Scope: covered hooks are `clock_gettime` (x86 raw tp 228 / arm64 113),
`gettimeofday` (96/169), `getrandom` (318/278), `clock_nanosleep` (230/115)
and `nanosleep` (35/101), plus the scheduler (FIFO and `detsched2` mode 2).
The legacy `time()`/`times()` surface (x86 `__x64_sys_time` nr 201 vs arm64
`__arm64_sys_times` nr 153), paths/PID/stat/ASLR outputs, timerfd/POSIX
timers and compat/per-CPU paths are outside the claim. Measured backing:
`docs/arm64-parity.md` (full trace hash `69e27bee710b00d1`, 10/10 runs on
each architecture, per-category `h_order`/`h_clock`/`h_gtod`/`h_rand`/
`h_sleep`/`h_cons` equal).

---

# Virtual timer queue and independent clock objects (Lean 4, TMR-2 / CLK-1; N-4 remainder)

`TimerQ.lean` models the two N-4 leftovers: the timer surface (`timerfd`/POSIX
interval timers) and per-object clocks.

**Timer queue** (`TQ { entries : List Entry, clock, nextSeq }`; `Entry { id,
deadline, seq, interval }`; order `keyLe a b := a.deadline < b.deadline ∨
(a.deadline = b.deadline ∧ a.seq ≤ b.seq)`):

| theorem | statement (informal) |
|---|---|
| `insertE_perm`, `insertE_sorted`, `filter_pairwise` | sorted-insert keeps the queue sorted; filtering a sorted queue stays sorted |
| `arm_sorted`, `cancel_sorted`, `due_sorted` | every operation preserves the `(deadline, seq)` order |
| `due_mem` | `e ∈ due ↔ e ∈ entries ∧ e.deadline ≤ clock` |
| `due_head_min` | the head of the due list is the minimum-due entry under `(deadline, seq)` |
| `expire_fires_head`, `expire_none_iff` | `expireStep` fires exactly the minimum-due timer, `none` iff nothing is due |
| `expire_oneshot_removed` | a one-shot timer is removed after firing |
| `expire_interval_rearms` | a periodic timer re-enters at `deadline + interval` with `seq = nextSeq`, `nextSeq` +1 |
| `cancel_removes`, `arm_sets`, `arm_unique` | cancel removes every entry with that id; arm inserts the requested deadline and is unique per id |
| `expiry_order_key` | due list is ordered by `(deadline, insertion)` |
| `events_deterministic`, `expiry_sequence_unique` | **same state (seed) ⇒ same expiry sequence**: the event list is a pure function of the queue |
| `tie_break_example`, `tie_break_example_second`, `earlier_deadline_first`, `cancel_example`, `interval_rearm_example`, `interval_next_period` | concrete `decide` traces: equal deadlines in insertion order, earlier deadline first, cancelled timer never fires, periodic re-arm at +interval |

**Independent clock objects** (`ClockObjs { ctr : Nat → Nat }`, one read counter per
object = per process / per timerfd; `value seed c o = DetsimClock.vclock seed
(c.ctr o)`): `read_self` (+1 on the read object), `read_other`, `read_does_not_move_other`,
`read_advances_self`, `two_reads_strict`, `value_valid`, `read_commute_other`,
`read_commute_counter` (reads of two different objects commute; each reading is
the already-proved `vclock`).

**C refinement**: `shared/timerq_core.h` is the fixed-capacity C twin (`TQ_MAX = 4`,
sorted array, arm/cancel/due/step); `formal/cbmc/timerq_refinement.cpp` proves the
same properties with CBMC — **21 assertions, `VERIFICATION SUCCESSFUL`** (run
locally with CBMC 6.11.0; wired into `cbmc/run.sh` as `timerq_core.h ... 21 --unwind 12`).
Note: on macOS the unrelated `inv_refinement.cpp` / `seed_core_refinement.cpp` do
not parse against the macOS SDK headers with CBMC 6.11; `timer_refinement.cpp`,
`fault_refinement.cpp` and `timerq_refinement.cpp` do verify there.

**Not proved:** the timer queue is not yet wired into `detsim_ptrace.c`'s global
`virt_ns` (the C twin is a library with its own CBMC proof, not called by the
tracer); the timer expiry is not yet an effect point in a recorded trace
(CLK/TMR replay link); ordering under concurrent real interrupts is not modelled.
# A4 eBPF effect core: decision logic extracted and refined against `VOp` (N-15 remainder)

Added 2027-01-01. `shared/eff_core.h` extracts the pure decision logic of
`kernel/a4/src/detsim_eff.c` so it can be refined independently of the BPF
loader: which hooks the mask attaches (`eff_mask_clock/rng/time/sleep/skip`,
`eff_attach_sleep`, `eff_need_tick_map`), which syscalls are overridden
(`eff_clock_syscall`, `eff_rand_syscall`, `eff_time_hook`), the visible clock
values (`eff_clock_gettime`, `eff_gettimeofday`, `eff_time_value`) and the
sleep-skip tick advance (`eff_sleep_delta`, `eff_sleep_abs_target`,
`eff_sleep_next`). `detsim_eff.c` now calls these predicates in its loader
branching, and `formal/EffCore.lean` mirrors the same functions against the
Lean `VOp` moves in `Clock.lean`.

| theorem | statement (informal) |
|---|---|
| `eff_clock_eq_tick` | `clock_gettime` nanoseconds == `(VOp.tick n).apply effEpochNs` (the same `ns_of_tick` rewrite) |
| `eff_gettimeofday_of_vclock` | `gettimeofday` is the same clock as `(sec, usec = nsec/1000)` from `vclock` |
| `eff_time_eq_vtime` | `time()` hook value == `vtime seed n` |
| `eff_sleep_monotone` | a skipped sleep never moves the tick counter backwards |
| `eff_sleep_skip_no_advance` | mask bit 16 (`doAdv = false`) leaves the tick counter unchanged |
| `eff_sleep_rel_eq_vop` | for exact-millisecond inputs, relative sleep == `VOp.sleepRel` |
| `eff_sleep_abs_eq_vop` | for exact-millisecond inputs and `sec ≥ epoch`, absolute sleep == `VOp.sleepAbs` |

**Refinement harness.** `formal/cbmc/eff_refinement.cpp` contains 22
`__CPROVER_assert`s covering mask-bit combinations, syscall dispatch, the
clock/gtod/time values, relative/absolute sleep advance (including the
minimal-ceiling property and no-backwards), and the bit-16 no-advance rule;
`formal/cbmc/run.sh` registers it (`eff_core.h`, 22 assertions, `--unwind 8`).
`formal/cbmc/eff_selftest.c` is an FTLC-built concrete test over the same
obligations and runs from `formal/verify.sh` (`eff_selftest: all checks passed`).

**Scope / limitation (honest).** The Lean side (`lake build EffCore`) and the
FTLC concrete selftest are measured locally. The CBMC binary is not installed on
this macOS work machine and the Docker image pull failed, so the 22 CBMC
assertions are written and registered but were **not** machine-checked in this
run; `formal/verify.sh` reports the existing `[cbmc] NOT MEASURED` line. The
claim is limited to the extracted pure decision logic: the BPF bytecode bodies
themselves and the `kernel/a4` loader's raw `bpf()` calls are not refined.

---

# arm64 vDSO dispatch, 4096-byte cap, kernel RNG patch body (Lean 4, N-7 / RNG-1)

`VdsoRng.lean` makes the three N-7 residuals explicit on top of `RngTask.lean`:

**1. arm64 vDSO `vgetrandom` dispatch** (`arch/arm64/kernel/vdso/vgetrandom.c`,
`apply_arm64_vdso_patch.py`). `vdispatch hasFpsimd opaqueAllOnes noArgs`:
`ARM64_HAS_FPSIMD` → `cvdso` (opaque vDSO state, bypasses the seeded syscall
table); else the `opaque_len == ~0UL && !buffer && !len && !flags` probe → `-ENOSYS`;
else `syscall`. `vdispatchPatched` always `syscall`.

| theorem | statement (informal) |
|---|---|
| `patched_always_syscall` | the patched dispatcher always takes the syscall path |
| `unpatched_cap_takes_cvdso`, `unpatched_cap_takes_cvdso_any` | with the FP/SIMD cap the unpatched vDSO takes the opaque generator (the N-7 bypass witness) |
| `unpatched_no_cap_syscall`, `unpatched_enosys_guard` | without the cap: syscall, or `-ENOSYS` on the probe |
| `patched_arm64_eq_x86`, `patched_length` | **patched arm64 = x86 fill** (same seeded bytes, exact length) |
| `unpatched_returns_opaque` | unpatched-with-cap returns the opaque bytes whatever the seed |
| `opaque_zero_differs_from_seeded` | concrete witness (`decide`): zero opaque block ≠ seeded x86 stream for task (seed 7, pid 1, tgid 1) |
| `enosys_delivers_nothing` | the `-ENOSYS` probe returns no bytes |
| `x86Fill_state`, `n7_arm64_patched_replays` | same `(key, ctr)` ⇒ identical patched-arm64 bytes (replay / seed sensitivity) |

**2. eBPFOS getrandom cap** `rngCap = 4096`: `ebpfosGetrandom s len` serves
`len ≤ 4096` from the seeded stream and returns `-EINVAL` above.

`cap_is_4096`, `cap_exact_4096`, `cap_below_ok_len`, `cap_above_einval`,
`cap_boundary_refuses_4097`, `cap_replay`, `cap_divergence` (above the cap the
unbounded fill would still produce `len` bytes — the cap is the one bounded
exception to `RandContract.length`).

**3. Kernel RNG patch body** (`detsim_rng_next64`, `detsim_rng_fill`,
`detsim_rng_on()` gate, `get_random_u64` fast path):
`kernel_next64_matches_body`, `kernel_next64_ctr`, `kernel_fill_length`,
`kernel_fill_ctr_strict`, `kernel_fill_first_chunk`, `gate_active_uses_seeded`,
`gate_inactive_ignores_seed`, `gate_inactive_nondeterministic`,
`u64_matches_next64`, `u32_deterministic`, `u32_advances_ctr`.

**Not covered here:** the kernel patch body is not refined by CBMC (there is no
shared C twin of `detsim_rng_fill`); the arm64 vDSO path is a model witness, not
a trace differential (the arm64 differential probe is a separate N-7 item); the
4096 cap is modelled on the eBPFOS component, not wired to a live run.

# Oracle callback bodies and the observation differential (Lean 4, N-11 / ORC-1..3)

`OracleCallbacks.lean` models the callback *bodies* of `oracle/src/inv.cpp` on
top of the `OracleCore.lean` predicates (the C predicates themselves are the
CBMC-proved image of `inv_core.hpp`, `formal/cbmc/inv_refinement.cpp`, and
`OracleCore.lean` links them to `Oracle.lean`):

- `inv_op_begin` → `opBegin sig size` captures the `Snap` (before picture).
- `inv_op_end` → `opEnd snap sigAfter sizeAfter rc compact recover` returns
  `(atomicity fires, monotonicity fires)`; atomicity is evaluated only when
  `rc < 0` (the same gate as `checks[INV_ATOMICITY]++`), monotonicity always
  with the compact/recover flags.
- `inv_fsync_done` → `fsyncDone rc disk mem`: fires iff `rc ≥ 0`, the durable
  source is readable (`disk ≠ 0xdeadbeef`) and `disk ≠ mem`.
- `inv_recover_done` → `recoverDone rc disk mem` (same shape) and
  `idempotenceDone s1 s2 r2 avail`: with a successful second recovery the
  signature must be unchanged; with a failed second recovery the durable source
  readability decides.

| theorem | statement (informal) |
|---|---|
| `opBegin_deterministic`, `opEnd_deterministic`, `fsyncDone_deterministic`, `recoverDone_deterministic`, `idempotenceDone_deterministic` | **determinism**: the same input yields the same judgement (definitional `rfl`) |
| `opEnd_obs_only`, `fsyncDone_obs_only`, `recoverDone_obs_only`, `idempotenceDone_obs_only` | **observation differential**: equal observation tuples ⇒ equal decision (the verdict depends on the observations alone, not on workload state) |
| `opEnd_atomicity_eq`, `opEnd_monotonicity_eq`, `fsyncDone_eq`, `recoverDone_eq`, `idempotenceDone_eq` | each body's verdict equals the `OracleCore`/`inv_core.hpp` predicate on the same observations (`cFireAtomicity`/`cFireDurability`/`cFireRecovery`/`cFireMonotonicity`/`cFireIdempotence`) |
| `unreadable_never_fires`, `fsync_rc_neg_never_fires`, `recover_rc_neg_never_fires` | `INV_UNREADABLE` (0xdeadbeef) and `rc < 0` never fire durability/recovery |
| `monotonicity_flag_exempt`, `monotonicity_shrink_fires` | compact/recover flags exempt a shrink; a shrink with no flag and `rc ≥ 0` fires monotonicity |
| `atomicity_failed_op_fires` | a failed op that changed the signature fires atomicity |
| `idempotence_second_ok`, `idempotence_unreadable_after_failure` | idempotence after a successful/failed second recovery |
| `vector_check`, `vector_check_sound` | 5 generated observations (`vClean`, `vAtomicity`, `vShrink`, `vCompact`, `vShrinkFailed`) decide to the expected verdicts, by `decide` |

**Not covered here:** the observation *producer* (what `sig`, `durable_sig`,
`size` and `recover` return for a concrete workload, on disk and under fault)
is not part of this file; the vectors are generated observations, not replayed
traces from a live run.

# Oracle observation producer: seed events → observations → verdicts (Lean 4, N-11 / ORC-4)

`OracleProducer.lean` closes the ORC loop: it produces the observation tuple
that `OracleCallbacks.lean` judges from a seed file and the fault-event
semantics of `Fault.lean`.

- **Model workload** (`kvd2i`-shaped): 16-key table, in-memory journal, durable
  journal copy; `put`/`del` append records, `fsync` makes the journal durable,
  `compact` shrinks with the compact flag, `recover` replays the durable journal
  with the `inv_recover_done` second recovery (idempotence observation).
  `stateSig`/`replay` mirror `state_sig`/`sig_from_journal` in `UInt32`.
- **Fault**: `diskFaultAt plan seq` = first active `disk.errno` event from
  `Fault.diskChoice` gated by the seeded `Fault.pctFires` roll.
- **Spec**: `SeedSpec { seed, cfg, ops, events }`; `obsOfSpec buggy sp : List
  Step`, `verdictsOfSpec buggy sp = (obsOfSpec …).map judge`, where `judge`
  applies `opBegin`/`opEnd`/`fsyncDone`/`recoverDone`/`idempotenceDone`.

| theorem | statement (informal) |
|---|---|
| `step_deterministic`, `diskFaultAt_deterministic`, `obsOf_deterministic` | the producer is a pure function (`rfl`) |
| `same_seed_same_observations`, `same_seed_same_verdicts`, `same_seed_fields` | **same seed ⇒ same observation sequence and same verdicts** |
| `diskFaultAt_filter` (+ `find?_filter_of_imp`) | only `disk.errno` events reach the producer; net.loss / net.delay / other kinds do not |
| `judge_obs_only`, `verdict_from_observation` | the verdict is computed by `OracleCallbacks` from the observations alone |
| `clean_run_clean` (`decide`) | clean seed (put, fsync, del, recover, no events) → no verdict fires |
| `buggy_put_fault_atomicity`, `good_put_fault_no_atomicity` (`decide`) | a `disk.errno` write fault at seq 0 fires atomicity on the buggy workload (table written before journal) and not on the corrected one |
| `fault_outside_window_inert`, `net_loss_irrelevant` (`decide`) | an out-of-window fault and net.loss events do not change the observations |
| `observations_seed_sensitive` (`decide`) | different op bytes give different observation sequences |
| `compact_shrink_exempt`, `produced_shrink_flagged` (`decide`) | a produced shrink is always flagged (compact/recover) and does not fire monotonicity |
| `recover_observation_idempotent` (`decide`) | recover step produces `s1 = s2`, `r2 = 0` |
| `pct_roll_seed_dependent` (`decide`) | the pct roll depends on the seed |

**Not covered:** the workload is a Lean model of `kvd2i.cpp`, not the compiled
binary; the event `ops` mask, `path` glob and `count` counter are not applied
(the fault is a per-`seq` disk kill selected by kind and window); the config
byte "fsync every put" and the capacity-triggered `'C'` compaction branch are
not modelled; durability/recovery/idempotence violations are not exercised on
the good workload (they are not produced by this model), so their firing is
covered only at the `OracleCallbacks` vector level.

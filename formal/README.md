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

Fault semantics: `Fault.lean` models half-open windows (`inWindow`), seeded
percentage rolls (`pctFires`), count lifetimes (`countAllows`), first/last
active event selection (`firstActive`, `lastActive`) and proves
`inWindow_iff`, `inWindow_excludes_closed`, `pctFires_zero`, `pctFires_100`,
`countAllows_unlimited`, `countAllows_exhausted`, `countAllows_mono`,
`firstActive_is_active`, `fault_decisions_deterministic`.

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

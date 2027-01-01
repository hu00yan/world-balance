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

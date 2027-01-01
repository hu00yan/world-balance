# The five oracle invariants — formal definitions and their implementation

`oracle/src/inv.cpp` evaluates five invariants through four workload callbacks
(`oracle/src/inv.hpp`: `sig()`, `durable_sig()`, `size()`, `recover()`). This note
writes each one down as a predicate on the observed step and pairs it with the
exact check in the code and with the machine-checked Lean definition in
[`formal/Oracle.lean`](../formal/Oracle.lean).

All Lean statements below are proved (no `sorry`; only Lean's standard axioms
`propext`, `Quot.sound`, `Classical.choice` — see `formal/Axioms.lean`).

## Observation vocabulary

At every check point the oracle sees a triple — `DetsimOracle.Obs`:

| Lean field | `inv_env` callback | meaning |
|---|---|---|
| `mem : Nat` | `sig(ctx)` | committed in-memory state signature |
| `disk : Option Nat` | `durable_sig(ctx)` | signature obtained by replaying the durable log; `none` = `INV_UNREADABLE` (injected I/O fault) |
| `sz : Nat` | `size(ctx)` | monotone size (e.g. journal length) |

and the completed action — `DetsimOracle.Act`: `.op rc compact` (an operation;
`rc < 0` failed; `compact` marks a successful compaction), `.fsync rc`,
`.recover rc`.

## Definitions ↔ implementation

| invariant | formal definition (`formal/Oracle.lean`) | meaning | check in `oracle/src/inv.cpp` | when |
|---|---|---|---|---|
| **atomicity** | `Atomicity b a (.op rc _) :≡ rc < 0 → a.mem = b.mem` | a failed operation (`rc < 0`) must not change committed state | `inv_op_end`, lines 47–55: `if (rc < 0) { checks[INV_ATOMICITY]++; if (env.sig(ctx) != cur.sig) viols… }` | every operation that returns `rc < 0` |
| **durability** | `Durability a (.fsync rc) :≡ rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem` | after a successful `fsync`, replaying the durable log reproduces the committed state; an unreadable durable source is skipped, not a violation | `inv_fsync_done`, lines 68–79: `if (rc < 0) return; disk = durable_sig(); if (disk == INV_UNREADABLE) return; if (disk != sig(ctx)) viols…` | every successful `fsync` |
| **recovery_consistency** | `RecoveryConsistency a (.recover rc) :≡ rc ≥ 0 → a.disk = none ∨ a.disk = some a.mem` | after a successful recovery, replaying the durable log reproduces the committed state | `inv_recover_done`, lines 81–92: `if (rc < 0) return; disk = durable_sig(); if (disk != INV_UNREADABLE && disk != sig(ctx)) viols…` | every successful `recover` |
| **monotonicity** | `Monotonicity b a (.op rc compact) :≡ (rc ≥ 0 ∧ compact) ∨ a.sz ≥ b.sz`; `(.recover rc) :≡ rc ≥ 0 ∨ a.sz ≥ b.sz`; `(.fsync _) :≡ a.sz ≥ b.sz` | the monotone size never shrinks, except on a successful `compact` or a successful `recover` | `inv_op_end`, lines 58–65: `checks[INV_MONOTONICITY]++; now = size(); exempt = rc ≥ 0 && (flags & (INV_F_COMPACT|INV_F_RECOVER)); if (now < cur.size && !exempt) viols…` | every operation (and every `recover` reported through `inv_op_end`) |
| **idempotence** | `Idempotence second sourceReadable a`: `second = none → sourceReadable = false`; `second = some m → m = a.mem` | running recovery a second time leaves committed state unchanged; a retry that fails only because the durable source became unreadable does not fire | `inv_recover_done`, lines 95–110: `s1 = sig(); r2 = recover(); s2 = sig(); if (r2 < 0) fire = (durable_sig() != INV_UNREADABLE); else fire = (s2 != s1)` | after every successful `recover` |

`sig()`, `durable_sig()` and `size()` are captured at `inv_op_begin` (lines
31–38) and compared at the end of the op (`inv_op_end`) or after
fsync/recover, exactly as the `b`/`a` pair in the Lean predicates.

## The checks are sound and complete

For each invariant the workflow of the C code is a Boolean checker that is
proved equivalent to the predicate above:

| checker (`Oracle.lean`) | theorem |
|---|---|
| `checkAtomicity b a act` | `checkAtomicity_iff : checkAtomicity b a act = true ↔ Atomicity b a act` |
| `checkDurability a` | `checkDurability_iff` (with the `rc < 0` early return folded in) |
| `checkRecoveryConsistency a` | `checkRecoveryConsistency_iff` |
| `checkMonotonicity b a act` | `checkMonotonicity_iff` |
| `checkIdempotence second sourceReadable a` | `checkIdempotence_iff` |

So the oracle fires exactly when the corresponding invariant is false under
these definitions — no missed violations and no firing on a state that
satisfies the definition (the `INV_UNREADABLE` skip and the compact/recover
exemption are part of both sides).

## The definitions are not vacuous

`Oracle.lean` carries one witness per mutant class (`KVD_MUT=0..4` in
`oracle/workload/kvd2i.c`), each proved with `by decide`:

| witness | mutant it models | checker fires |
|---|---|---|
| `wAtomicity` | failed `put` leaves memory ahead of the pre-state | `checkAtomicity ⟨0,…⟩ ⟨1,…⟩ (.op (-5) false) = false` |
| `wDurability` | `KVD_MUT=1`: journal only in memory (`disk=0`, `mem=1`) | `checkDurability ⟨1, some 0, 0⟩ = false` |
| `wRecovery` | `KVD_MUT=2`: recovery drops the last journal record | `checkRecoveryConsistency ⟨1, some 0, 0⟩ = false` |
| `wMonotonicity` | `KVD_MUT=3`: failed write resets size `18 → 0` | `checkMonotonicity ⟨…,18⟩ ⟨…,0⟩ (.op (-5) false) = false` |
| `wIdempotence` | `KVD_MUT=4`: second recovery mutates the table | `checkIdempotence (some 7) true ⟨1,…⟩ = false` |
| `wClean` | a clean step | all five checkers `= true` |

`witnesses_all` proves the conjunction; `formal/.lake/build/bin/oracle-verify`
runs it in CI.

## How this meets the deterministic-replay model (`formal/Detsim.lean`)

Durability and recovery consistency both compare *the state obtained by
replaying the durable log* against *the live committed state*. In the effect
model a durable log is an effect table `T` and replay is the interpreter
`runT`:

- `Detsim.runT_replay`: replaying the table recorded by a live run reproduces
  the live run step for step — so for a pure replay implementation the
  replayed signature equals the live signature (durability, recovery
  consistency at the level of the deterministic core).
- `DetsimOracle.replay_matches_live`: the same statement specialised to the
  table interpreter, used as the link to the oracle's `durable_sig()`.
- `DetsimOracle.recovery_deterministic`: one log and one start state have at
  most one recovery outcome — the functional determinism behind both replay
  checks.
- `DetsimOracle.recoverByReplay_idempotent`: a recovery that ignores current
  memory and replays the durable log from the start configuration is
  idempotent (`recover (recover s) = recover s`).

What is *not* covered by the model: the concrete C callback bodies inside each
workload (e.g. `kvd2`'s `sig()`/`recover()`), which is why the oracle also
ships the mutant matrix and random fault-plan scans in `oracle/README.md`.

## Verify

```sh
make formal                  # from the repo root
# or
cd formal && bash verify.sh  # lake build + axiom audit + witnesses + Python differential
```

CI: `.github/workflows/formal.yml` runs the same script on every push/PR; a
failed proof, a `sorryAx` dependency, a false witness, or a canonical-text /
hash mismatch against `seed/detsim_seed.py` turns the check red.

## Code-level refinement: `inv.cpp` ↔ `Oracle.lean` (CBMC + Lean bridge)

The predicates above are now linked to the actual implementation, not just to
an inspection mapping:

- `oracle/src/inv_core.hpp` is the pure decision layer (`inv_fire_atomicity`,
  `inv_fire_durability`, `inv_fire_recovery_consistency`,
  `inv_fire_monotonicity`, `inv_fire_idempotence`); `inv.cpp` calls it at every
  check point. Each function returns `1` iff the invariant fires.
- **CBMC** (`formal/cbmc/inv_refinement.cpp`, run by `formal/cbmc/run.sh`)
  proves for all nondeterministic observations, return codes and flags that the
  actual `inv.cpp` violation counters equal the negated predicate:
  `7/7 assertions: VERIFICATION SUCCESSFUL` (atomicity, monotonicity for
  `.op`/`.recover`/`.fsync`, durability, recovery_consistency, idempotence).
  CI installs `cbmc` and runs it with `WB_REQUIRE_CBMC=1` as part of
  `make formal`; without `cbmc` locally the step prints `NOT MEASURED` (never a
  silent green claim).
- **Lean bridge** (`formal/OracleCore.lean`) defines the Lean images of the C
  functions and proves each one equals the negation of the `Oracle.lean`
  predicate: `cFireAtomicity_refines`, `cFireDurability_refines`,
  `cFireRecovery_refines`, `cFireMonotonicity_refines`,
  `cFireIdempotence_refines`. Combined with the existing `check*_iff` theorems
  this closes "implementation = specification" for the five checker decisions.
- Scope / honesty: this proves the *decision predicates* and their wiring in
  the called paths; it does not prove the workload callback bodies (`sig`,
  `durable_sig`, `size`, `recover`), and custom invariants / lightweight
  assertions remain unformalised (spec gap N-11).

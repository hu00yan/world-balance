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

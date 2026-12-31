/-!
# Detsim: a small formal model of deterministic simulation with algebraic effects

We model the deterministic core of a simulator as an abstract state machine `S` that
can only observe the outside world at **effect points**.  Every effect point is a
boundary the kernel/model cannot resolve by itself; it is answered by an *oracle*
(the seed: a function from effect index to answer) and the answer is recorded in a
per-branch **effect table**.

The simulator operations we model:

* `stepO` — execute one effect point against an oracle (the kernel boundary).
* `suspend`/`resume` — a run may be stopped after any number of steps and continued
  later from the saved configuration (`runO_add`).
* `fork` — a snapshot is forked into two branches that share memory copy-on-write
  (value semantics: two independent configurations).
* `rollback` — restore a snapshot: restore the state and **truncate the effect
  table** to the length it had at the snapshot (`restore`, `capture`).

Everything here is proved against Lean's kernel (no axioms beyond `propext`/`Quot.sound`
if any, and no `sorry`).
-/

namespace Detsim

/-- Effect requests: the boundary between the deterministic core and the world. -/
inductive Eff where
  | sys (op : Nat)   -- kernel boundary: a syscall / device operation
  | tick             -- virtual clock read
  | sched            -- scheduler point: suspend the current continuation
  deriving DecidableEq, Repr

/-- Answers returned by the world at an effect point. -/
abbrev Ans := Nat

/-- An oracle is the seed: a total function from effect index to answer. -/
abbrev Oracle := Nat → Ans

/-- The machine interface of a deterministic core: its next effect request (`none`
means halted) and how an effect answer advances the state. -/
structure Core (S : Type) where
  req : S → Option Eff
  adv : S → Eff → Ans → S

/-- A branch configuration: machine state plus its effect table
(`tbl.length` is the index of the next effect point). -/
structure Cfg (S : Type) where
  st  : S
  tbl : List Ans

variable {S : Type}

/-! ## Live (oracle-driven) semantics -/

/-- One effect point against the oracle `O`. Halting is a stutter. -/
def stepO (c : Core S) (O : Oracle) (σ : Cfg S) : Cfg S :=
  match c.req σ.st with
  | none   => σ
  | some e => { st := c.adv σ.st e (O σ.tbl.length), tbl := σ.tbl ++ [O σ.tbl.length] }

/-- `n` steps of the live machine. -/
def runO (c : Core S) (O : Oracle) : Nat → Cfg S → Cfg S
  | 0,     σ => σ
  | n + 1, σ => stepO c O (runO c O n σ)

/-- Suspend after `n` steps, resume later for `d` more: the result is the
uninterrupted `n + d` step run.  Suspension is invisible to the terminal state. -/
theorem runO_add (c : Core S) (O : Oracle) (n d : Nat) (σ : Cfg S) :
    runO c O (n + d) σ = runO c O d (runO c O n σ) := by
  induction d with
  | zero => rfl
  | succ d ih =>
    show stepO c O (runO c O (n + d) σ) = stepO c O (runO c O d (runO c O n σ))
    rw [ih]

@[simp] theorem stepO_halt (c : Core S) (O : Oracle) (σ : Cfg S)
    (h : c.req σ.st = none) : stepO c O σ = σ := by
  simp [stepO, h]

theorem stepO_eff (c : Core S) (O : Oracle) (σ : Cfg S) (e : Eff)
    (h : c.req σ.st = some e) :
    stepO c O σ = { st := c.adv σ.st e (O σ.tbl.length),
                    tbl := σ.tbl ++ [O σ.tbl.length] } := by
  simp [stepO, h]

/-- The table only grows, and only at the tail: steps append at most one entry. -/
theorem stepO_tbl_len_le (c : Core S) (O : Oracle) (σ : Cfg S) :
    σ.tbl.length ≤ (stepO c O σ).tbl.length := by
  unfold stepO
  split
  · exact Nat.le_refl _
  · simp

theorem stepO_tbl_len_succ (c : Core S) (O : Oracle) (σ : Cfg S)
    (h : (stepO c O σ).tbl.length ≠ σ.tbl.length) :
    (stepO c O σ).tbl.length = σ.tbl.length + 1 := by
  unfold stepO at *
  split at h
  · exact absurd rfl h
  · simp

/-- Any table prefix is preserved by stepping (append-only). -/
theorem stepO_take (c : Core S) (O : Oracle) (σ : Cfg S) (k : Nat)
    (hk : k ≤ σ.tbl.length) :
    (stepO c O σ).tbl.take k = σ.tbl.take k := by
  unfold stepO
  split
  · rfl
  · have h : (σ.tbl ++ [O σ.tbl.length]).take k = (σ.tbl.take k) ++ (([O σ.tbl.length]).take (k - σ.tbl.length)) :=
      List.take_append
    rw [h]
    have hzero : k - σ.tbl.length = 0 := by omega
    rw [hzero, List.take_zero, List.append_nil]

theorem runO_tbl_len_le (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S) :
    σ.tbl.length ≤ (runO c O n σ).tbl.length := by
  induction n with
  | zero => exact Nat.le_refl _
  | succ n ih =>
    exact Nat.le_trans ih (stepO_tbl_len_le c O _)

theorem runO_tbl_len_le_add (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S) :
    (runO c O n σ).tbl.length ≤ σ.tbl.length + n := by
  induction n with
  | zero => simp [runO]
  | succ n ih =>
    have hlt : (stepO c O (runO c O n σ)).tbl.length ≤ (runO c O n σ).tbl.length + 1 := by
      unfold stepO
      split
      · omega
      · simp
    show (stepO c O (runO c O n σ)).tbl.length ≤ σ.tbl.length + (n + 1)
    omega

theorem runO_tbl_len_mono (c : Core S) (O : Oracle) (σ : Cfg S) {n m : Nat} (h : n ≤ m) :
    (runO c O n σ).tbl.length ≤ (runO c O m σ).tbl.length := by
  obtain ⟨d, rfl⟩ := Nat.exists_eq_add_of_le h
  have : runO c O (n + d) σ = runO c O d (runO c O n σ) := runO_add c O n d σ
  rw [this]
  exact runO_tbl_len_le c O d (runO c O n σ)

/-- Any prefix of a run's table is preserved. -/
theorem runO_take (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S) (k : Nat)
    (hk : k ≤ σ.tbl.length) :
    (runO c O n σ).tbl.take k = σ.tbl.take k := by
  induction n with
  | zero => rfl
  | succ n ih =>
    have h1 : (runO c O (n+1) σ).tbl.take k
        = (runO c O n σ).tbl.take k := by
      show (stepO c O (runO c O n σ)).tbl.take k = _
      exact stepO_take c O _ k (Nat.le_trans hk (runO_tbl_len_le c O n σ))
    rw [h1, ih]

/-! ## Determinism: the terminal configuration depends only on the answer sequence -/

theorem stepO_agree (c : Core S) (O₁ O₂ : Oracle) (σ : Cfg S)
    (h : O₁ σ.tbl.length = O₂ σ.tbl.length) : stepO c O₁ σ = stepO c O₂ σ := by
  unfold stepO
  split
  · rfl
  · rw [h]

/-- **Same-answer determinism.** If two oracles (seeds) agree on every effect index the
run can reach, the run is identical. -/
theorem runO_agree (c : Core S) (O₁ O₂ : Oracle) (n : Nat) (σ : Cfg S)
    (h : ∀ i, σ.tbl.length ≤ i → i < (runO c O₁ n σ).tbl.length + 1 → O₁ i = O₂ i) :
    runO c O₂ n σ = runO c O₁ n σ := by
  induction n with
  | zero => rfl
  | succ n ih =>
    have ih' : runO c O₂ n σ = runO c O₁ n σ := by
      apply ih
      intro i h1 h2
      apply h i h1
      have hmono := runO_tbl_len_mono c O₁ σ (Nat.le_succ n)
      simp only [Nat.succ_eq_add_one] at h2 hmono ⊢
      omega
    show stepO c O₂ (runO c O₂ n σ) = stepO c O₁ (runO c O₁ n σ)
    rw [ih']
    apply (stepO_agree c O₁ O₂ _ _).symm
    apply h
    · exact runO_tbl_len_le c O₁ n σ
    · have hmono := runO_tbl_len_mono c O₁ σ (Nat.le_succ n)
      simp only [Nat.succ_eq_add_one] at hmono ⊢
      omega

/-! ## Linearity: each effect point consumes exactly one fresh answer index -/

/-- Prefix-consistent table: entry `i` is the oracle's answer at `i`. -/
def TblSpec (O : Oracle) (t : List Ans) : Prop := ∀ i, i < t.length → t[i]? = some (O i)

theorem tblSpec_append_single (O : Oracle) (t : List Ans) (h : TblSpec O t) :
    TblSpec O (t ++ [O t.length]) := by
  intro i hi
  by_cases hlt : i < t.length
  · rw [List.getElem?_append_left hlt]
    exact h i hlt
  · have hi' : i = t.length := by
      simp at hi; omega
    subst hi'
    rw [List.getElem?_append_right (Nat.le_refl _)]
    simp

theorem stepO_tblSpec (c : Core S) (O : Oracle) (σ : Cfg S) (h : TblSpec O σ.tbl) :
    TblSpec O (stepO c O σ).tbl := by
  unfold stepO
  split
  · exact h
  · exact tblSpec_append_single O _ h

theorem runO_tblSpec (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S)
    (h : TblSpec O σ.tbl) : TblSpec O (runO c O n σ).tbl := by
  induction n with
  | zero => exact h
  | succ n ih =>
    exact stepO_tblSpec c O _ ih

/-- Number of effect points actually executed in `n` steps (halting stutters stop the count). -/
def effCount (c : Core S) (O : Oracle) : Nat → Cfg S → Nat
  | 0, _ => 0
  | n + 1, σ => match c.req σ.st with
      | none => 0
      | some _ => 1 + effCount c O n (stepO c O σ)

theorem effCount_halted (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S)
    (h : c.req σ.st = none) : effCount c O n σ = 0 := by
  cases n with
  | zero => rfl
  | succ n => simp [effCount, h]

/-- **Exactly-once accounting**: after `n` steps the table length has grown by exactly
the number of effect points executed — no answer is skipped, none consumed twice. -/
theorem effCount_len (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S) :
    (runO c O n σ).tbl.length = σ.tbl.length + effCount c O n σ := by
  induction n generalizing σ with
  | zero => simp [runO, effCount]
  | succ n ih =>
    have hexpand : runO c O (n + 1) σ = runO c O n (stepO c O σ) := by
      rw [Nat.add_comm n 1, runO_add c O 1 n σ]
      rfl
    rw [hexpand, ih (stepO c O σ)]
    cases h : c.req σ.st with
    | none =>
      have hs : stepO c O σ = σ := stepO_halt c O σ h
      have hz : effCount c O n σ = 0 := effCount_halted c O n σ h
      simp only [effCount, h]
      rw [hs, hz]
    | some e =>
      have hs : (stepO c O σ).tbl = σ.tbl ++ [O σ.tbl.length] := by
        rw [stepO_eff c O σ e h]
      have hlen : (stepO c O σ).tbl.length = σ.tbl.length + 1 := by rw [hs]; simp
      simp only [effCount, h]
      omega

/-! ## Snapshot, rollback, and table truncation -/

structure Snap (S : Type) where
  st     : S
  tblLen : Nat

/-- Take a snapshot of the current branch. -/
def capture (σ : Cfg S) : Snap S := ⟨σ.st, σ.tbl.length⟩

/-- **Rollback**: restore the snapshot state and truncate the effect table to the
length it had when the snapshot was taken. -/
def restore (snap : Snap S) (σ : Cfg S) : Cfg S :=
  { st := snap.st, tbl := σ.tbl.take snap.tblLen }

theorem restore_tbl_len (snap : Snap S) (σ : Cfg S) :
    (restore snap σ).tbl.length = min snap.tblLen σ.tbl.length := by
  simp [restore]

theorem restore_capture (σ₀ σ : Cfg S) (h : σ.tbl.take σ₀.tbl.length = σ₀.tbl) :
    restore (capture σ₀) σ = σ₀ := by
  simp [restore, capture, h]

/-- Rolling back a run to its start restores the start configuration exactly,
including the effect table. -/
theorem rollback_runO (c : Core S) (O : Oracle) (n : Nat) (σ₀ : Cfg S) :
    restore (capture σ₀) (runO c O n σ₀) = σ₀ := by
  apply restore_capture
  have hk : σ₀.tbl.length ≤ σ₀.tbl.length := Nat.le_refl _
  rw [runO_take c O n σ₀ σ₀.tbl.length hk, List.take_length]

/-- The truncated table has the snapshot's length (later entries are discarded). -/
theorem rollback_tbl_len (c : Core S) (O : Oracle) (n : Nat) (σ₀ : Cfg S) :
    (restore (capture σ₀) (runO c O n σ₀)).tbl.length = σ₀.tbl.length := by
  rw [rollback_runO]

/-- No entry written after the snapshot survives the rollback: its slot reads `none`. -/
theorem rollback_drops_discarded (c : Core S) (O : Oracle) (n : Nat) (σ₀ : Cfg S)
    (i : Nat) (hi : σ₀.tbl.length ≤ i) :
    ((restore (capture σ₀) (runO c O n σ₀)).tbl)[i]? = none := by
  rw [rollback_runO]
  have hle : σ₀.tbl.length ≤ i := hi
  exact List.getElem?_eq_none (by simpa using hle)

/-- **Rollback leaks nothing**: the future of the restored branch is the future of the
snapshot, whatever the discarded branch did (its answers, and the state they produced,
are both gone). -/
theorem rollback_no_leak (c : Core S) (O O' : Oracle) (n m : Nat) (σ₀ : Cfg S) :
    runO c O' m (restore (capture σ₀) (runO c O n σ₀)) = runO c O' m σ₀ := by
  rw [rollback_runO]

/-! ## Replay: running from the recorded table reproduces the oracle run -/

/-- Table-driven (replay) step.  `none` = the table ran out: the run is stuck,
which cannot happen for a table recorded by a complete oracle run. -/
def stepT (c : Core S) (T : List Ans) (σ : Cfg S) : Option (Cfg S) :=
  match c.req σ.st with
  | none => some σ
  | some e =>
    match T[σ.tbl.length]? with
    | none => none
    | some a => some { st := c.adv σ.st e a, tbl := σ.tbl ++ [a] }

def runT (c : Core S) (T : List Ans) : Nat → Cfg S → Option (Cfg S)
  | 0,     σ => some σ
  | n + 1, σ =>
    match runT c T n σ with
    | none    => none
    | some σ' => stepT c T σ'

theorem stepT_eq_stepO (c : Core S) (O : Oracle) (T : List Ans) (σ : Cfg S)
    (hT : TblSpec O T) (hlen : σ.tbl.length < T.length)
    (he : c.req σ.st ≠ none) : stepT c T σ = some (stepO c O σ) := by
  cases h : c.req σ.st with
  | none => exact absurd h he
  | some e =>
    have hlook : T[σ.tbl.length]? = some (O σ.tbl.length) := hT _ hlen
    simp only [stepT, h, hlook]
    rw [stepO_eff c O σ e h]

/-- **Replay determinism**: feeding the table recorded by an oracle run back into the
table interpreter reproduces the same configurations step for step. -/
theorem runT_replay (c : Core S) (O : Oracle) (N : Nat) (σ : Cfg S)
    (hσ : TblSpec O σ.tbl) :
    runT c (runO c O N σ).tbl N σ = some (runO c O N σ) := by
  have hT : TblSpec O (runO c O N σ).tbl := runO_tblSpec c O N σ hσ
  have aux : ∀ n, n ≤ N → runT c (runO c O N σ).tbl n σ = some (runO c O n σ) := by
    intro n
    induction n with
    | zero => intro _; rfl
    | succ n ih =>
      intro hn
      have ih' := ih (Nat.le_of_succ_le hn)
      have hmono : (runO c O n σ).tbl.length ≤ (runO c O N σ).tbl.length :=
        runO_tbl_len_mono c O σ (Nat.le_of_succ_le hn)
      simp only [runT, ih']
      by_cases h : c.req (runO c O n σ).st = none
      · have hs : stepT c (runO c O N σ).tbl (runO c O n σ) = some (runO c O n σ) := by
          simp [stepT, h]
        rw [hs]
        show some (runO c O n σ) = some (stepO c O (runO c O n σ))
        rw [stepO_halt c O _ h]
      · obtain ⟨e, he⟩ : ∃ e, c.req (runO c O n σ).st = some e := by
          cases hq : c.req (runO c O n σ).st with
          | none => exact absurd hq h
          | some e => exact ⟨e, rfl⟩
        have hstep : (stepO c O (runO c O n σ)).tbl.length
            = (runO c O n σ).tbl.length + 1 := by
          rw [stepO_eff c O _ e he]; simp
        have hmono2 : (stepO c O (runO c O n σ)).tbl.length
            ≤ (runO c O N σ).tbl.length := by
          have hsucc : runO c O (n + 1) σ = stepO c O (runO c O n σ) := rfl
          rw [← hsucc]
          exact runO_tbl_len_mono c O σ hn
        have hlt : (runO c O n σ).tbl.length < (runO c O N σ).tbl.length := by
          omega
        rw [stepT_eq_stepO c O _ _ hT hlt h]
        rfl
  exact aux N (Nat.le_refl N)

/-! ## Fork: COW branches are independent -/

structure Two (S : Type) where
  b0 : Cfg S
  b1 : Cfg S

@[ext] theorem Two.ext {S : Type} {a b : Two S} (h0 : a.b0 = b.b0) (h1 : a.b1 = b.b1) : a = b := by
  cases a; cases b; simp_all

def step0 (c : Core S) (O : Oracle) (sys : Two S) : Two S :=
  { sys with b0 := stepO c O sys.b0 }

def step1 (c : Core S) (O : Oracle) (sys : Two S) : Two S :=
  { sys with b1 := stepO c O sys.b1 }

def run0 (c : Core S) (O : Oracle) : Nat → Two S → Two S
  | 0,     sys => sys
  | n + 1, sys => step0 c O (run0 c O n sys)

def run1 (c : Core S) (O : Oracle) : Nat → Two S → Two S
  | 0,     sys => sys
  | n + 1, sys => step1 c O (run1 c O n sys)

theorem run0_b0 (c : Core S) (O : Oracle) (n : Nat) (sys : Two S) :
    (run0 c O n sys).b0 = runO c O n sys.b0 := by
  induction n with
  | zero => rfl
  | succ n ih => simp [run0, step0, ih, runO]

theorem run0_b1 (c : Core S) (O : Oracle) (n : Nat) (sys : Two S) :
    (run0 c O n sys).b1 = sys.b1 := by
  induction n with
  | zero => rfl
  | succ n ih => simp [run0, step0, ih]

theorem run1_b0 (c : Core S) (O : Oracle) (n : Nat) (sys : Two S) :
    (run1 c O n sys).b0 = sys.b0 := by
  induction n with
  | zero => rfl
  | succ n ih => simp [run1, step1, ih]

theorem run1_b1 (c : Core S) (O : Oracle) (n : Nat) (sys : Two S) :
    (run1 c O n sys).b1 = runO c O n sys.b1 := by
  induction n with
  | zero => rfl
  | succ n ih => simp [run1, step1, ih, runO]

/-- **Fork independence**: from a snapshot `(σ, σ)` (COW fork), stepping branch 0 never
touches branch 1: each branch's trajectory is exactly its solo run, whatever oracles
(seeds / fault schedules) they are given. -/
theorem fork_independent (c : Core S) (O₀ O₁ : Oracle) (n m : Nat) (σ : Cfg S) :
    run1 c O₁ m (run0 c O₀ n { b0 := σ, b1 := σ })
      = { b0 := runO c O₀ n σ, b1 := runO c O₁ m σ } := by
  apply Two.ext
  · rw [run1_b0, run0_b0]
  · rw [run1_b1, run0_b1]

/-- The two branch orders commute: interleaving does not matter. -/
theorem fork_commute (c : Core S) (O₀ O₁ : Oracle) (n m : Nat) (σ : Cfg S) :
    run1 c O₁ m (run0 c O₀ n { b0 := σ, b1 := σ })
      = run0 c O₀ n (run1 c O₁ m { b0 := σ, b1 := σ }) := by
  apply Two.ext
  · rw [run1_b0, run0_b0, run0_b0, run1_b0]
  · rw [run1_b1, run0_b1, run0_b1, run1_b1]

/-- Same oracle on both forks: the two branches stay identical forever. -/
theorem fork_twins (c : Core S) (O : Oracle) (n : Nat) (σ : Cfg S) :
    (run1 c O n (run0 c O n { b0 := σ, b1 := σ })).b0
      = (run1 c O n (run0 c O n { b0 := σ, b1 := σ })).b1 := by
  simp [run1_b0, run0_b0, run1_b1, run0_b1]

/-! ## A concrete machine: sanity checks and two bug witnesses

The model is abstract in `S`; here is a two-effect counter machine used to check the
definitions compute, and to show the theorems are not vacuous (naive shared-table fork
and un-truncated rollback both violate them). -/

namespace Demo

/-- state = (pc, accumulator); pc 0 performs `sys 1`, pc 1 performs `tick`. -/
def counterCore : Core (Nat × Nat) where
  req s := match s.1 with
    | 0 => some (Eff.sys 1)
    | 1 => some Eff.tick
    | _ => none
  adv s _ a := match s.1 with
    | 0 => (1, s.2 + a)
    | _ => (2, s.2 * 2 + a)

def σ0 : Cfg (Nat × Nat) := { st := (0, 0), tbl := [] }

/-- The seed for the demo: answer `i+1` at effect index `i`. -/
def seed : Oracle := fun i => i + 1

example : runO counterCore seed 3 σ0 = { st := (2, 4), tbl := [1, 2] } := rfl

example : restore (capture σ0) (runO counterCore seed 3 σ0) = σ0 := rfl

example : runT counterCore [1, 2] 2 σ0 = some (runO counterCore seed 2 σ0) := rfl

example : (run1 counterCore seed 1 (run0 counterCore (fun _ => 0) 2 { b0 := σ0, b1 := σ0 })).b0
    = runO counterCore (fun _ => 0) 2 σ0 := rfl

/-- Bug witness 1 — a fork that shares one global effect table. -/
structure Shared where
  st0 : Nat × Nat
  st1 : Nat × Nat
  tbl : List Ans

def stepShared0 (O : Oracle) (w : Shared) : Shared :=
  match counterCore.req w.st0 with
  | none => w
  | some e =>
    let a := O w.tbl.length
    { w with st0 := counterCore.adv w.st0 e a, tbl := w.tbl ++ [a] }

def stepShared1 (O : Oracle) (w : Shared) : Shared :=
  match counterCore.req w.st1 with
  | none => w
  | some e =>
    let a := O w.tbl.length
    { w with st1 := counterCore.adv w.st1 e a, tbl := w.tbl ++ [a] }

def sharedFork : Shared := { st0 := (0, 0), st1 := (0, 0), tbl := [] }

/-- Solo branch 1 from the snapshot takes answer `seed 0 = 1`; under a shared table it
takes `seed 1 = 2` after branch 0 stepped once — cross-branch pollution. -/
example : (stepShared1 seed (stepShared0 seed sharedFork)).st1 = (1, 2) := rfl
example : (runO counterCore seed 1 σ0).st = (1, 1) := rfl
example : (stepShared1 seed (stepShared0 seed sharedFork)).st1 ≠ (runO counterCore seed 1 σ0).st := by decide

/-- Bug witness 2 — a rollback that restores state but forgets to truncate the table. -/
def badRestore (snap : Snap (Nat × Nat)) (σ : Cfg (Nat × Nat)) : Cfg (Nat × Nat) :=
  { st := snap.st, tbl := σ.tbl }

example : (runO counterCore seed 2 (badRestore (capture σ0) (runO counterCore seed 2 σ0))).st
    = (2, 10) := rfl
example : (runO counterCore seed 2 σ0).st = (2, 4) := rfl
example : (2, 10) ≠ (2, 4) := by decide

end Demo

end Detsim

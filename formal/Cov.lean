/-!
# Coverage-guided exploration vs blind exploration (COV-1..4, N-10)

Model of the `wb covloop` loop (`src/wb/cmd_covloop.cpp`): a finite deterministic
mutation graph over seeds, a coverage function `cov : Seed → List Behav`, a corpus
and the set of seen behaviours (= the frontier is `Behav \ seen`).

Two arms are modelled on the same probe budget:

* **guided** (`cov`,`covbh`): a candidate is any child of a seed in the corpus,
  and it joins the corpus iff it covers a behaviour not yet seen;
* **blind**: every candidate is a child of the init seed; the corpus never grows.

Proved below (see README "Coverage guidance vs blind"):
  `blind_confined` / `blind_never_reaches` — blind can only observe behaviours
  covered at depth ≤ 1 from the init seed, at any budget;
  `guided_chain_reaches` — a novel-behaviour chain of length `d` is fully in the
  corpus after `d` sweeps (each sweep = one probe per child of the corpus);
  `cov_probe_deterministic` / `accept_feedback_pure` — COV-1: a probe's outcome
  depends only on the seed, and the acceptance decision only on `(seen, cov cand)`;
  `witness_*` — the separation on a concrete depth-2 world, so nothing is vacuous.
-/

namespace DetsimCov

abbrev Seed := Nat
abbrev Behav := Nat

/-- The mutation graph and the coverage function of one target. -/
structure World where
  init : Seed
  child : Seed → List Seed
  cov : Seed → List Behav

/-- Exploration state: accepted seeds (corpus) and behaviours seen so far. -/
structure St where
  corpus : List Seed
  seen : List Behav

def initSt (w : World) : St := { corpus := [w.init], seen := w.cov w.init }

/-- A candidate is *novel* when it covers a behaviour not seen yet. -/
def novelB (w : World) (seen : List Behav) (c : Seed) : Bool :=
  (w.cov c).any (fun b => decide (b ∉ seen))

/-- One probe under the coverage gate: a novel candidate joins the corpus,
either way the run's behaviours enter `seen`. -/
def tryAccept (w : World) (c : Seed) (st : St) : St :=
  if novelB w st.seen c then
    { corpus := st.corpus ++ [c], seen := st.seen ++ w.cov c }
  else
    { corpus := st.corpus, seen := st.seen ++ w.cov c }

/-- All candidates one probe can produce from the current corpus. -/
def children (w : World) (st : St) : List Seed := st.corpus.flatMap w.child

/-- One sweep: probe every child of every corpus seed (the corpus is fixed for
the duration of a sweep; new accepts take effect on the next sweep). -/
def sweep (w : World) (st : St) : St :=
  (children w st).foldl (fun st c => tryAccept w c st) st

/-- `d` sweeps of the guided loop. -/
def sweeps (w : World) : Nat → St → St
  | 0, st => st
  | d + 1, st => sweep w (sweeps w d st)

/-! ## Static facts about a probe and a sweep -/

theorem novelB_iff (w : World) (seen : List Behav) (c : Seed) :
    novelB w seen c = true ↔ ∃ b ∈ w.cov c, b ∉ seen := by
  unfold novelB
  rw [List.any_eq_true]
  constructor
  · rintro ⟨b, hb, hs⟩
    exact ⟨b, hb, by simpa using hs⟩
  · rintro ⟨b, hb, hs⟩
    exact ⟨b, hb, by simpa using hs⟩

theorem tryAccept_seen (w : World) (c : Seed) (st : St) :
    (tryAccept w c st).seen = st.seen ++ w.cov c := by
  unfold tryAccept
  split <;> rfl

theorem tryAccept_corpus (w : World) (c : Seed) (st : St) :
    (tryAccept w c st).corpus = st.corpus ∨
    (tryAccept w c st).corpus = st.corpus ++ [c] := by
  unfold tryAccept
  split
  · exact Or.inr rfl
  · exact Or.inl rfl

theorem mem_tryAccept_corpus {w : World} {c : Seed} {st : St} {s : Seed}
    (h : s ∈ (tryAccept w c st).corpus) : s ∈ st.corpus ∨ s = c := by
  unfold tryAccept at h
  by_cases hn : novelB w st.seen c = true
  · simp [hn] at h
    rcases h with h | h
    · exact Or.inl h
    · exact Or.inr (by simpa using h)
  · simp [hn] at h
    exact Or.inl h

theorem seen_mono_tryAccept {w : World} {c : Seed} {st : St} {b : Behav}
    (h : b ∈ st.seen) : b ∈ (tryAccept w c st).seen := by
  rw [tryAccept_seen]
  exact List.mem_append_left _ h

theorem corpus_mono_tryAccept {w : World} {c : Seed} {st : St} {s : Seed}
    (h : s ∈ st.corpus) : s ∈ (tryAccept w c st).corpus := by
  rcases tryAccept_corpus w c st with hc | hc <;> rw [hc]
  · exact h
  · exact List.mem_append_left _ h

theorem foldl_seen (w : World) (xs : List Seed) (st : St) :
    (xs.foldl (fun st c => tryAccept w c st) st).seen = st.seen ++ xs.flatMap w.cov := by
  induction xs generalizing st with
  | nil => simp
  | cons x xs ih =>
      rw [List.foldl_cons, ih (tryAccept w x st), tryAccept_seen, List.flatMap_cons,
        List.append_assoc]

theorem foldl_corpus_mem (w : World) (xs : List Seed) (st : St) (s : Seed)
    (h : s ∈ (xs.foldl (fun st c => tryAccept w c st) st).corpus) :
    s ∈ st.corpus ∨ s ∈ xs := by
  induction xs generalizing st with
  | nil => exact Or.inl h
  | cons x xs ih =>
      rw [List.foldl_cons] at h
      rcases ih (tryAccept w x st) h with hc | hc
      · rcases mem_tryAccept_corpus hc with hc | rfl
        · exact Or.inl hc
        · exact Or.inr (List.mem_cons_self ..)
      · exact Or.inr (List.mem_cons_of_mem _ hc)

theorem foldl_seen_mem (w : World) (xs : List Seed) (st : St) (b : Behav)
    (h : b ∈ (xs.foldl (fun st c => tryAccept w c st) st).seen) :
    b ∈ st.seen ∨ b ∈ xs.flatMap w.cov := by
  rw [foldl_seen] at h
  exact List.mem_append.mp h

theorem foldl_corpus_mono (w : World) (xs : List Seed) (st : St) (s : Seed)
    (h : s ∈ st.corpus) :
    s ∈ (xs.foldl (fun st c => tryAccept w c st) st).corpus := by
  induction xs generalizing st with
  | nil => exact h
  | cons x xs ih => rw [List.foldl_cons]; exact ih (tryAccept w x st) (corpus_mono_tryAccept h)

/-- If a candidate covers a behaviour that is fresh w.r.t. the state and unique to
it among the candidates of the sweep, the gate accepts it. -/
theorem foldl_accepts (w : World) (xs : List Seed) (st : St) (c : Seed) (b : Behav)
    (hc : c ∈ xs) (hb : b ∈ w.cov c) (hnot : b ∉ st.seen)
    (huniq : ∀ c' ∈ xs, c' ≠ c → b ∉ w.cov c') :
    c ∈ (xs.foldl (fun st c => tryAccept w c st) st).corpus := by
  induction xs generalizing st with
  | nil => cases hc
  | cons x xs ih =>
      rw [List.foldl_cons]
      by_cases hxc : x = c
      · subst hxc
        have hnov : novelB w st.seen x = true :=
          (novelB_iff w st.seen x).mpr ⟨b, hb, hnot⟩
        have hmem : x ∈ (tryAccept w x st).corpus := by
          unfold tryAccept
          simp [hnov]
        exact foldl_corpus_mono w xs (tryAccept w x st) x hmem
      · rcases List.mem_cons.mp hc with hcx | hcmem
        · exact absurd hcx.symm hxc
        · have hne : b ∉ w.cov x := huniq x (List.mem_cons_self ..) hxc
          have hnot' : b ∉ (tryAccept w x st).seen := by
            rw [tryAccept_seen]
            intro hbb
            rcases List.mem_append.mp hbb with h1 | h1
            · exact hnot h1
            · exact hne h1
          exact ih (tryAccept w x st) hcmem hnot'
            (fun c' hc' hne' => huniq c' (List.mem_cons_of_mem _ hc') hne')

theorem sweep_seen_eq (w : World) (st : St) :
    (sweep w st).seen = st.seen ++ (children w st).flatMap w.cov :=
  foldl_seen w (children w st) st

theorem sweep_corpus_mem (w : World) (st : St) (s : Seed)
    (h : s ∈ (sweep w st).corpus) : s ∈ st.corpus ∨ s ∈ children w st :=
  foldl_corpus_mem w (children w st) st s h

theorem sweep_seen_mono (w : World) (st : St) (b : Behav) (h : b ∈ st.seen) :
    b ∈ (sweep w st).seen := by
  rw [sweep_seen_eq]
  exact List.mem_append_left _ h

theorem sweep_corpus_mono (w : World) (st : St) (s : Seed) (h : s ∈ st.corpus) :
    s ∈ (sweep w st).corpus :=
  foldl_corpus_mono w (children w st) st s h

theorem sweep_accepts (w : World) (st : St) (c : Seed) (b : Behav)
    (hc : c ∈ children w st) (hb : b ∈ w.cov c) (hnot : b ∉ st.seen)
    (huniq : ∀ c' ∈ children w st, c' ≠ c → b ∉ w.cov c') :
    c ∈ (sweep w st).corpus :=
  foldl_accepts w (children w st) st c b hc hb hnot huniq

theorem sweep_seen_children (w : World) (st : St) (c : Seed) (h : c ∈ children w st)
    (b : Behav) (hb : b ∈ w.cov c) : b ∈ (sweep w st).seen := by
  rw [sweep_seen_eq]
  exact List.mem_append_right _ (List.mem_flatMap.mpr ⟨c, h, hb⟩)


/-! ## Blind exploration is confined to depth ≤ 1 -/

/-- Every behaviour blind exploration can ever observe, at any budget. -/
def blindCover (w : World) : List Behav :=
  w.cov w.init ++ (w.child w.init).flatMap w.cov

/-- The behaviours blind has seen after `k` probes (`probe` is its rng stream). -/
def blindSeen (w : World) (probe : Nat → Seed) (k : Nat) : List Behav :=
  w.cov w.init ++ ((List.range k).map probe).flatMap w.cov

theorem blind_confined (w : World) (probe : Nat → Seed)
    (hblind : ∀ i, probe i ∈ w.child w.init) (k : Nat) :
    ∀ b, b ∈ blindSeen w probe k → b ∈ blindCover w := by
  intro b hb
  unfold blindSeen at hb
  rcases List.mem_append.mp hb with h1 | h1
  · unfold blindCover
    exact List.mem_append_left _ h1
  · unfold blindCover
    apply List.mem_append_right
    rcases List.mem_flatMap.mp h1 with ⟨c, hc, hbc⟩
    rcases List.mem_map.mp hc with ⟨i, _, rfl⟩
    exact List.mem_flatMap.mpr ⟨probe i, hblind i, hbc⟩

/-- **Blind never reaches a behaviour outside the init seed's one-probe reach**,
whatever the probe budget. -/
theorem blind_never_reaches (w : World) (t : Behav) (hout : t ∉ blindCover w)
    (probe : Nat → Seed) (hblind : ∀ i, probe i ∈ w.child w.init) (k : Nat) :
    t ∉ blindSeen w probe k :=
  fun h => hout (blind_confined w probe hblind k t h)

/-! ## Guided exploration reaches a novel chain one depth per sweep -/

inductive Reach (w : World) : Nat → Seed → Prop
  | zero : Reach w 0 w.init
  | succ {d : Nat} {p s : Seed} : Reach w d p → s ∈ w.child p → Reach w (d + 1) s

/-- `s` is reachable from the init seed in at most `d` mutations. -/
def Corpo (w : World) (d : Nat) (s : Seed) : Prop := ∃ j, j ≤ d ∧ Reach w j s

theorem Corpo_mono {w : World} {d d' : Nat} {s : Seed} (h : Corpo w d s) (hle : d ≤ d') :
    Corpo w d' s := by
  rcases h with ⟨j, hj, hr⟩
  exact ⟨j, Nat.le_trans hj hle, hr⟩

theorem Reach_corpus (w : World) (d : Nat) :
    ∀ s, s ∈ (sweeps w d (initSt w)).corpus → Corpo w d s := by
  induction d with
  | zero =>
      intro s hs
      simp [sweeps, initSt] at hs
      subst hs
      exact ⟨0, Nat.le_refl _, Reach.zero⟩
  | succ d ih =>
      intro s hs
      rw [sweeps] at hs
      rcases sweep_corpus_mem w (sweeps w d (initSt w)) s hs with h | h
      · exact Corpo_mono (ih s h) (Nat.le_succ d)
      · rcases List.mem_flatMap.mp h with ⟨p, hp, hs⟩
        rcases ih p hp with ⟨j, hj, hr⟩
        refine ⟨j + 1, ?_, Reach.succ hr hs⟩
        omega

theorem sweep_corpus_Reach_bound (w : World) (d : Nat) (st : St)
    (hin : ∀ s, s ∈ st.corpus → Corpo w d s) :
    ∀ s, s ∈ (sweep w st).corpus → Corpo w (d + 1) s := by
  intro s hs
  rcases sweep_corpus_mem w st s hs with h | h
  · exact Corpo_mono (hin s h) (Nat.le_succ d)
  · rcases List.mem_flatMap.mp h with ⟨p, hp, hs⟩
    rcases hin p hp with ⟨j, hj, hr⟩
    refine ⟨j + 1, ?_, Reach.succ hr hs⟩
    omega

/-- Every behaviour seen after `d` sweeps is covered by a seed at depth ≤ `d + 1`. -/
theorem seen_corpus_bound (w : World) : ∀ d, ∀ b, b ∈ (sweeps w d (initSt w)).seen →
    ∃ s, Corpo w (d + 1) s ∧ b ∈ w.cov s := by
  intro d
  induction d with
  | zero =>
      intro b hb
      refine ⟨w.init, ⟨0, Nat.le_succ 0, Reach.zero⟩, ?_⟩
      simpa [sweeps, initSt] using hb
  | succ d ih =>
      intro b hb
      rw [sweeps, sweep_seen_eq] at hb
      rcases List.mem_append.mp hb with h1 | h1
      · rcases ih b h1 with ⟨s, hC, hbs⟩
        exact ⟨s, Corpo_mono hC (Nat.le_succ (d + 1)), hbs⟩
      · rcases List.mem_flatMap.mp h1 with ⟨c, hc, hbc⟩
        rcases List.mem_flatMap.mp hc with ⟨p, hp, hpc⟩
        rcases Reach_corpus w d p hp with ⟨j, hj, hr⟩
        exact ⟨c, ⟨j + 1, by omega, Reach.succ hr hpc⟩, hbc⟩

/-- A behaviour covered by exactly one seed: that seed is in the corpus after `j`
sweeps or its behaviour is still unseen. -/
theorem unique_novel_visible (w : World) (c : Seed) (b : Behav)
    (hb : b ∈ w.cov c) (huniq : ∀ t, t ≠ c → b ∉ w.cov t) (j : Nat) :
    c ∈ (sweeps w j (initSt w)).corpus ∨ b ∉ (sweeps w j (initSt w)).seen := by
  induction j with
  | zero =>
      by_cases hc : c = w.init
      · left
        simp [sweeps, initSt, hc]
      · right
        simp only [sweeps, initSt]
        intro hmem
        exact huniq w.init (fun h => hc h.symm) hmem
  | succ j ih =>
      by_cases hchild : c ∈ children w (sweeps w j (initSt w))
      · left
        rw [sweeps]
        rcases ih with hcorp | hseen
        · exact sweep_corpus_mono w _ c hcorp
        · exact sweep_accepts w _ c b hchild hb hseen (fun c' _ hne => huniq c' hne)
      · rw [sweeps, sweep_seen_eq]
        rcases ih with hcorp | hseen
        · left
          exact sweep_corpus_mono w _ c hcorp
        · right
          intro hmem
          rcases List.mem_append.mp hmem with h1 | h1
          · exact hseen h1
          · rcases List.mem_flatMap.mp h1 with ⟨c', hc', hbc⟩
            have hcc' : c' = c := by
              by_cases h : c' = c
              · exact h
              · exact absurd hbc (huniq c' h)
            rw [← hcc'] at hchild
            exact hchild hc'

/-- A behaviour covered by exactly one seed is in the corpus of sweep `j + 1` if
that seed is a child of the corpus after sweep `j`. -/
theorem step_enters_corpus (w : World) (c : Seed) (b : Behav) (j : Nat)
    (hchild : c ∈ children w (sweeps w j (initSt w)))
    (hb : b ∈ w.cov c) (huniq : ∀ t, t ≠ c → b ∉ w.cov t) :
    c ∈ (sweeps w (j + 1) (initSt w)).corpus := by
  rw [sweeps]
  rcases unique_novel_visible w c b hb huniq j with hcorp | hseen
  · exact sweep_corpus_mono w _ c hcorp
  · exact sweep_accepts w _ c b hchild hb hseen (fun c' _ hne => huniq c' hne)

/-- **Guided separation.** A chain `ch 0 = init, ch (i+1) ∈ child (ch i)` whose
steps each carry a witness behaviour `bh i` covered by no other seed is fully in
the corpus after `d` sweeps, so `bh d ∈ cov (ch d)` is seen within the budget. -/
theorem guided_chain_reaches (w : World) (d : Nat) (ch : Nat → Seed) (bh : Nat → Behav)
    (h0 : ch 0 = w.init)
    (hedge : ∀ i, i < d → ch (i + 1) ∈ w.child (ch i))
    (hbh : ∀ i, 1 ≤ i → i ≤ d → bh i ∈ w.cov (ch i))
    (huniq : ∀ i, 1 ≤ i → i ≤ d → ∀ t, t ≠ ch i → bh i ∉ w.cov t) :
    ch d ∈ (sweeps w d (initSt w)).corpus := by
  induction d with
  | zero =>
      simp [sweeps, initSt, h0]
  | succ d ih =>
      have hchd : ch d ∈ (sweeps w d (initSt w)).corpus :=
        ih (fun i hi => hedge i (Nat.lt_trans hi (Nat.lt_succ_self d)))
           (fun i h1 h2 => hbh i h1 (Nat.le_trans h2 (Nat.le_succ d)))
           (fun i h1 h2 => huniq i h1 (Nat.le_trans h2 (Nat.le_succ d)))
      have hchild : ch (d + 1) ∈ children w (sweeps w d (initSt w)) := by
        exact List.mem_flatMap.mpr ⟨ch d, hchd, hedge d (Nat.lt_succ_self d)⟩
      exact step_enters_corpus w (ch (d + 1)) (bh (d + 1)) d hchild
        (hbh (d + 1) (by omega) (Nat.le_refl (d + 1)))
        (huniq (d + 1) (by omega) (Nat.le_refl (d + 1)))

/-- The target behaviour of a novel chain is seen by the guided loop after `d` sweeps. -/
theorem guided_reaches_target (w : World) (d : Nat) (hd : 1 ≤ d)
    (ch : Nat → Seed) (bh : Nat → Behav)
    (h0 : ch 0 = w.init)
    (hedge : ∀ i, i < d → ch (i + 1) ∈ w.child (ch i))
    (hbh : ∀ i, 1 ≤ i → i ≤ d → bh i ∈ w.cov (ch i))
    (huniq : ∀ i, 1 ≤ i → i ≤ d → ∀ t, t ≠ ch i → bh i ∉ w.cov t) :
    bh d ∈ (sweeps w d (initSt w)).seen := by
  have hcorp := guided_chain_reaches w d ch bh h0 hedge hbh huniq
  -- every corpus member's coverage is in `seen`
  have hmem : ∀ j, ∀ s ∈ (sweeps w j (initSt w)).corpus,
      ∀ b ∈ w.cov s, b ∈ (sweeps w j (initSt w)).seen := by
    intro j
    induction j with
    | zero =>
        intro s hs b hb
        simp [sweeps, initSt] at hs
        subst hs
        simp [sweeps, initSt, hb]
    | succ j ih =>
        intro s hs b hb
        rw [sweeps] at hs ⊢
        rcases sweep_corpus_mem w (sweeps w j (initSt w)) s hs with h | h
        · exact sweep_seen_mono w _ b (ih s h b hb)
        · exact sweep_seen_children w _ s h b hb
  exact hmem d (ch d) hcorp (bh d) (hbh d hd (Nat.le_refl d))

/-! ## COV-1: the probe is a function of the seed, the gate a function of its inputs -/

/-- COV-1: a probe is `cov` of the seed alone — the corpus, the seen set and the
step index are not arguments of the run. -/
def probe (w : World) (c : Seed) : List Behav := w.cov c

theorem cov_probe_deterministic (w : World) (c : Seed) : probe w c = w.cov c := rfl

/-- Feedback is pure: two states with the same seen set accept the same candidate,
and the run's behaviours update `seen` identically whatever the corpus. -/
theorem accept_feedback_pure (w : World) (c : Seed) (st1 st2 : St)
    (hseen : st1.seen = st2.seen) :
    novelB w st1.seen c = novelB w st2.seen c ∧
    (tryAccept w c st1).seen = (tryAccept w c st2).seen := by
  constructor
  · rw [hseen]
  · rw [tryAccept_seen, tryAccept_seen, hseen]

/-- The seen set after a sweep is the old seen set plus the coverage of the probed
candidates: the loop's bookkeeping is a fold over probe outcomes only. -/
theorem seen_from_probes (w : World) (st : St) :
    (sweep w st).seen = st.seen ++ (children w st).flatMap w.cov :=
  sweep_seen_eq w st

/-! ## A concrete depth-2 world: guided reaches, blind never does -/

/-- init 0 → {1,2}; 1 → {3}; behaviour 103 sits at depth 2 (`cov 3 = [103]`). -/
def wWitness : World :=
  { init := 0
    child := fun s => match s with
      | 0 => [1, 2]
      | 1 => [3]
      | _ => []
    cov := fun s => match s with
      | 0 => [100]
      | 1 => [101]
      | 2 => [102]
      | 3 => [103]
      | _ => [] }

theorem witness_blind_cannot : (103 : Behav) ∉ blindCover wWitness := by decide

theorem witness_guided_reaches :
    (103 : Behav) ∈ (sweeps wWitness 2 (initSt wWitness)).seen := by decide

theorem witness_blind_needs_any_budget :
    ∀ k, (103 : Behav) ∉ blindSeen wWitness (fun _ => 1) k :=
  fun k => blind_never_reaches wWitness 103 witness_blind_cannot (fun _ => 1)
    (fun _ => by decide) k

/-- The separation is not vacuous: guided covers a behaviour blind can never see,
in 2 sweeps = 3 probes (children of [0] then children of [0,1,2] up to 3). -/
theorem witness_separation :
    (103 : Behav) ∉ blindCover wWitness ∧
    (103 : Behav) ∈ (sweeps wWitness 2 (initSt wWitness)).seen ∧
    (wWitness.child wWitness.init).length = 2 := by decide


/-! ## Empirical lemma: the recorded `wb covloop` runs (`covloop/README.md` §6–7)

The numbers below are the measured kvd fault-plan loop results in the repo
(`wb covloop --iters 2000 --reps 5 --arms covbh,blind`), stored ×10 as `Nat`s.
`formal/diff_cov_table.py` re-parses `covloop/README.md` and fails CI if these
literals drift from the README. -/

/-- Coverage plus behaviour-hash arm (`covbh`), final distinct coverage ids, 5 reps. -/
def empCovbhIds : List Nat := [38, 38, 38, 38, 38]

/-- Blind arm, final distinct coverage ids, 5 reps. -/
def empBlindIds : List Nat := [33, 33, 33, 33, 33]

/-- Distinct behaviours per rep: `covbh` = 12,11,14,13,15 (mean 13.0); blind = 2.0. -/
def empCovbhBehav : List Nat := [12, 11, 14, 13, 15]

def empBlindBehavX10 : Nat := 20

/-- Trajectory iteration marks (README §6). -/
def empIters : List Nat := [10, 25, 50, 100, 200, 500, 1000, 2000]

/-- Mean coverage ids at the iteration marks, ×10. -/
def empTrajBlind : List Nat := [294, 312, 312, 330, 330, 330, 330, 330]
def empTrajCovbh : List Nat := [264, 282, 320, 322, 350, 368, 370, 370]

def pairwiseLt (xs ys : List Nat) : Bool :=
  xs.all (fun a => ys.all (fun b => decide (b < a)))

def suffixGe (i : Nat) (g b : List Nat) : Bool :=
  ((List.zip g b).drop i).all (fun p => decide (p.2 ≤ p.1))

theorem emp_guided_terminal_wins_bool : pairwiseLt empCovbhIds empBlindIds = true := by decide

/-- **Empirical separation**: in every one of the 5 measured reps the guided arm
ends with strictly more coverage ids than blind (38 vs 33). -/
theorem emp_guided_terminal_wins : ∀ a ∈ empCovbhIds, ∀ b ∈ empBlindIds, b < a :=
  fun a ha b hb => by
    have h := emp_guided_terminal_wins_bool
    unfold pairwiseLt at h
    rw [List.all_eq_true] at h
    have h2 := h a ha
    rw [List.all_eq_true] at h2
    exact of_decide_eq_true (h2 b hb)

/-- **Honest caveat**: at iteration 10 blind is ahead (29.4 vs 26.4 ids) — the flat
shallow part of the plan space is easier by blind mutation (README §6). -/
theorem emp_blind_leads_shallow :
    empTrajBlind[0]? = some 294 ∧ empTrajCovbh[0]? = some 264 ∧ 264 < 294 := by decide

/-- Blind is also ahead at iteration 100 (33.0 vs 32.2): the crossover is shallow. -/
theorem emp_blind_leads_at_100 :
    empTrajBlind[3]? = some 330 ∧ empTrajCovbh[3]? = some 322 := by decide

/-- From iteration 200 on, guided is at least level with blind at every mark. -/
theorem emp_guided_not_below_late :
    suffixGe 4 empTrajCovbh empTrajBlind = true := by decide

/-- Guided ends strictly ahead (37.0 vs 33.0 at 2000 iterations). -/
theorem emp_guided_terminal_traj :
    empTrajCovbh[7]? = some 370 ∧ empTrajBlind[7]? = some 330 := by decide

/-- 6.5x distinct behaviours: 65 = 12+11+14+13+15 vs 5 reps × 2.0 (scaled ×10: 100). -/
theorem emp_behaviours_more :
    (empCovbhBehav.sum == 65) = true ∧ (5 * empBlindBehavX10 = 100) ∧ 100 < 65 * 10 := by decide

/-- Probes spent by the guided loop: every child of the corpus is one probe. -/
def probeCount (w : World) : Nat → St → Nat
  | 0, _ => 0
  | d + 1, st => (children w (sweeps w d st)).length + probeCount w d st

/-- The guided budget in probes: `d` sweeps cost sum over sweeps of the corpus
frontier's child count. -/
theorem guided_probe_budget (w : World) (d : Nat) :
    probeCount w (d + 1) (initSt w) =
      (children w (sweeps w d (initSt w))).length + probeCount w d (initSt w) := rfl

/-- The depth-2 witness separates under an explicit budget: 5 probes (2 + 3) of
guided exploration see behaviour 103; blind never sees it at any budget. -/
theorem witness_budget :
    probeCount wWitness 2 (initSt wWitness) = 5 ∧
    (103 : Behav) ∈ (sweeps wWitness 2 (initSt wWitness)).seen ∧
    ∀ k, (103 : Behav) ∉ blindSeen wWitness (fun _ => 1) k := by
  refine ⟨by decide, witness_guided_reaches, witness_blind_needs_any_budget⟩

end DetsimCov

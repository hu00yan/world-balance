import Sched

/-!
# Userspace `wb run --sched` cursor round-robin + `task_prio` fold (SCH-3, SCH-2; N-6)

Two tails of N-6:

* **SCH-3 userspace pick** (`serial_pick` in `harness/src/detsim_ptrace.c`):
  among the READY tracees pick the smallest ordinal `> last_ord`, else the
  smallest ordinal; a `sched.pick at= actor=` plan event forces that actor when
  it is READY. This file models the round-robin cursor, proves the cursor
  rotates through the ready ordinals (no starvation) and that the pick is
  deterministic.
* **SCH-2 hash fold**: the Lean model of `task_prio` in
  `kernel/arm64/src/detsched2.bpf.c` (FNV-1a fold of the 16-byte `comm` seeded
  with the offset basis xor seed, then the `>> 33` / `* 0xff51afd7ed558ccd`
  mixer), with pinned vectors checked by `formal/diff_task_prio.py`.
-/

namespace DetsimSchedPick

abbrev Ord := Nat

/-! ## `task_prio`: the kernel hash fold (UInt64 arithmetic) -/

/-- FNV-1a fold of the 16-byte `comm`, seeded with the offset basis xor seed. -/
def fnvFold (seed : UInt64) (bs : List UInt8) : UInt64 :=
  bs.foldl (fun h b => (h ^^^ b.toUInt64) * 1099511628211) (1469598103934665603 ^^^ seed)

/-- The full `task_prio`: fold then the 64-bit final mixer. -/
def taskPrio (seed : UInt64) (comm : List UInt8) : UInt64 :=
  let h := (fnvFold seed comm ^^^ (fnvFold seed comm >>> 33)) * 0xff51afd7ed558ccd
  h ^^^ (h >>> 33)

theorem taskPrio_deterministic (seed : UInt64) (comm : List UInt8) :
    taskPrio seed comm = taskPrio seed comm := rfl

/-- Bucket index from the kernel hash: `task_prio & 3`. -/
def prioBucket (seed : UInt64) (comm : List UInt8) : Nat :=
  (taskPrio seed comm &&& 3).toNat

theorem prioBucket_deterministic (seed : UInt64) (comm : List UInt8) :
    prioBucket seed comm = prioBucket seed comm := rfl

/-! ## Userspace round-robin cursor (`serial_pick`) -/

/-- The cut predicate: element fits "≤ cursor". -/
def leP (last : Ord) : Ord → Bool := fun x => decide (x ≤ last)

/-- Round-robin pick as the code does it: smallest ready ordinal `> last`
(`dropWhile (≤ last)` then its head), else the smallest ready ordinal
(`head?`); `none` when nothing is ready. -/
def pickRR (last : Ord) (s : List Ord) : Option Ord :=
  match s.dropWhile (leP last) with
  | x :: _ => some x
  | [] => s.head?

/-- `sched.pick` forcing: the forced actor wins if it is READY, otherwise the
round-robin rule stands (exactly `serial_pick`: the forced loop falls through). -/
def pickF (forced : Ord) (last : Ord) (s : List Ord) : Option Ord :=
  if forced > 0 ∧ forced ∈ s then some forced else pickRR last s

/-- The circular rotation of the ready list starting just after the cursor. -/
def rrRot (last : Ord) (s : List Ord) : List Ord :=
  s.dropWhile (leP last) ++ s.takeWhile (leP last)

/-- The pick sequence: `k` picks from cursor `last` on a fixed ready list. -/
def pickSeq (s : List Ord) : Nat → Ord → List Ord
  | 0, _ => []
  | k + 1, last =>
      match pickRR last s with
      | none => []
      | some m => m :: pickSeq s k m

/-! ## `takeWhile` / `dropWhile` on a strictly ascending ready list -/

theorem takeWhile_append_all (p : Ord → Bool) :
    ∀ (A B : List Ord), (∀ x ∈ A, p x = true) → (A ++ B).takeWhile p = A ++ B.takeWhile p
  | [], B, _ => by simp
  | a :: as, B, h => by
      have ha : p a = true := h a (by simp)
      have hrest : ∀ x ∈ as, p x = true := fun x hx => h x (by simp [hx])
      simp only [List.cons_append, List.takeWhile_cons, ha, ite_true]
      rw [takeWhile_append_all p as B hrest]

theorem dropWhile_append_all (p : Ord → Bool) :
    ∀ (A B : List Ord), (∀ x ∈ A, p x = true) → (A ++ B).dropWhile p = B.dropWhile p
  | [], B, _ => by simp
  | a :: as, B, h => by
      have ha : p a = true := h a (by simp)
      have hrest : ∀ x ∈ as, p x = true := fun x hx => h x (by simp [hx])
      simp only [List.cons_append, List.dropWhile_cons, ha, ite_true]
      exact dropWhile_append_all p as B hrest

theorem mem_of_mem_dropWhile (p : Ord → Bool) :
    ∀ {l : List Ord} {x : Ord}, x ∈ l.dropWhile p → x ∈ l
  | [], x, h => by simp at h
  | a :: t, x, h => by
      by_cases hp : p a = true
      · simp only [List.dropWhile_cons, hp, ite_true] at h
        exact List.mem_cons_of_mem _ (mem_of_mem_dropWhile p h)
      · simp only [List.dropWhile_cons, hp] at h
        exact h

theorem mem_takeWhile_p (p : Ord → Bool) :
    ∀ {l : List Ord} {x : Ord}, x ∈ l.takeWhile p → p x = true
  | [], x, h => by simp at h
  | a :: t, x, h => by
      by_cases hp : p a = true
      · simp only [List.takeWhile_cons, hp, ite_true, List.mem_cons] at h
        rcases h with rfl | h
        · exact hp
        · exact mem_takeWhile_p p h
      · simp only [List.takeWhile_cons, hp] at h
        simp at h

theorem mem_of_mem_takeWhile (p : Ord → Bool) :
    ∀ {l : List Ord} {x : Ord}, x ∈ l.takeWhile p → x ∈ l
  | [], x, h => by simp at h
  | a :: t, x, h => by
      by_cases hp : p a = true
      · rw [List.takeWhile_cons, if_pos hp] at h
        rcases List.mem_cons.mp h with rfl | h
        · simp
        · exact List.mem_cons_of_mem _ (mem_of_mem_takeWhile p h)
      · rw [List.takeWhile_cons, if_neg hp] at h
        simp at h

theorem sorted_takeWhile (p : Ord → Bool) :
    ∀ {l : List Ord}, l.Pairwise (· < ·) → (l.takeWhile p).Pairwise (· < ·)
  | [], _ => by simp
  | a :: t, hs => by
      by_cases hp : p a = true
      · rw [List.takeWhile_cons, if_pos hp]
        rw [List.pairwise_cons]
        constructor
        · intro x hx
          exact (List.pairwise_cons.mp hs).1 x (mem_of_mem_takeWhile p hx)
        · exact sorted_takeWhile p (List.pairwise_cons.mp hs).2
      · rw [List.takeWhile_cons, if_neg hp]
        exact List.Pairwise.nil

theorem sorted_dropWhile (p : Ord → Bool) :
    ∀ {l : List Ord}, l.Pairwise (· < ·) → (l.dropWhile p).Pairwise (· < ·)
  | [], _ => by simp
  | a :: t, hs => by
      by_cases hp : p a = true
      · simp only [List.dropWhile_cons, hp, ite_true]
        exact sorted_dropWhile p (List.pairwise_cons.mp hs).2
      · simp only [List.dropWhile_cons, hp]
        exact hs

theorem dropWhile_head_gt (last : Ord) :
    ∀ {l : List Ord} {x : Ord}, l.Pairwise (· < ·) → x ∈ l.dropWhile (leP last) → last < x
  | [], x, _, h => by simp at h
  | a :: t, x, hs, h => by
      rw [List.pairwise_cons] at hs
      by_cases hp : leP last a = true
      · simp only [List.dropWhile_cons, hp, ite_true] at h
        exact dropWhile_head_gt last hs.2 h
      · simp only [List.dropWhile_cons, hp] at h
        have hnot : ¬ (a ≤ last) := by simpa [leP] using hp
        have hla : last < a := Nat.lt_of_not_le hnot
        rcases List.mem_cons.mp h with rfl | hx
        · exact hla
        · exact Nat.lt_trans hla (hs.1 x hx)

theorem dropWhile_eq_self_of_all_false (p : Ord → Bool) :
    ∀ {l : List Ord}, (∀ x ∈ l, p x = false) → l.dropWhile p = l
  | [], _ => by simp
  | a :: t, h => by
      have ha : p a = false := h a (by simp)
      rw [List.dropWhile_cons, ha]
      simp

theorem pickRR_none_iff_empty (last : Ord) (s : List Ord) :
    pickRR last s = none ↔ s = [] := by
  cases s with
  | nil => simp [pickRR]
  | cons a t =>
    constructor
    · intro hh
      unfold pickRR at hh
      cases h : (a :: t).dropWhile (leP last) with
      | cons x u => simp [h] at hh
      | nil => simp [h] at hh
    · intro hh
      simp at hh

theorem pickRR_some_mem (last : Ord) (s : List Ord) (m : Ord)
    (h : pickRR last s = some m) : m ∈ s := by
  unfold pickRR at h
  cases hdw : s.dropWhile (leP last) with
  | cons x t =>
      rw [hdw] at h
      simp only [Option.some.injEq] at h
      subst h
      have hmem : x ∈ s.dropWhile (leP last) := by rw [hdw]; simp
      exact mem_of_mem_dropWhile (leP last) hmem
  | nil =>
      rw [hdw] at h
      simp only [List.head?_eq_some_iff] at h
      rcases h with ⟨t, rfl⟩
      simp

theorem pickRR_eq_rotation_head (last : Ord) (s : List Ord) :
    pickRR last s = (rrRot last s).head? := by
  unfold pickRR rrRot
  cases hdw : s.dropWhile (leP last) with
  | cons x t => simp
  | nil =>
      simp only [List.nil_append]
      have ht : s.takeWhile (leP last) = s := by
        have h := List.takeWhile_append_dropWhile (p := leP last) (l := s)
        rw [hdw] at h
        simpa using h
      rw [ht]

/-! ## Rotation successor and fairness -/

/-- Rotation successor: with `m` the head of the rotation after `last`, the
rotation after `m` is the previous rotation left-shifted by one. -/
theorem rrRot_succ (s : List Ord) (hs : s.Pairwise (· < ·)) (hne : s ≠ []) (last : Ord) :
    ∃ m, (rrRot last s).head? = some m ∧ rrRot m s = (rrRot last s).tail ++ [m] := by
  have hsplit : s.takeWhile (leP last) ++ s.dropWhile (leP last) = s :=
    List.takeWhile_append_dropWhile
  have hsTW : (s.takeWhile (leP last)).Pairwise (· < ·) := sorted_takeWhile (leP last) hs
  have hsDW : (s.dropWhile (leP last)).Pairwise (· < ·) := sorted_dropWhile (leP last) hs
  cases hB : s.dropWhile (leP last) with
  | nil =>
      have hAeq : s.takeWhile (leP last) = s := by
        have h := hsplit
        rw [hB] at h
        simpa using h
      cases htw : s.takeWhile (leP last) with
      | nil => rw [htw] at hAeq; exact absurd hAeq.symm hne
      | cons m At =>
          refine ⟨m, ?_, ?_⟩
          · unfold rrRot
            rw [hB, htw]
            simp
          · have hsEq : s = m :: At := by rw [← hAeq, htw]
            have hrotEq : rrRot last s = m :: At := by
              unfold rrRot
              rw [hB, htw]
              simp
            have hAt : ∀ x ∈ At, leP m x = false := by
              intro x hx
              have hpc : ∀ x ∈ At, m < x := by
                have h2 := List.pairwise_cons.mp (by rw [htw] at hsTW; exact hsTW)
                exact h2.1
              have hlt : m < x := hpc x hx
              have hnm : ¬ (x ≤ m) := Nat.not_le.mpr hlt
              simp [leP, hnm]
            have hmm : leP m m = true := by simp [leP]
            rw [hrotEq]
            unfold rrRot
            rw [hsEq, List.dropWhile_cons, if_pos hmm, List.takeWhile_cons, if_pos hmm]
            have hdwAt : At.dropWhile (leP m) = At := dropWhile_eq_self_of_all_false (leP m) hAt
            have htwAt : At.takeWhile (leP m) = [] := by
              cases At with
              | nil => rfl
              | cons a' as =>
                  have hf : leP m a' = false := hAt a' (by simp)
                  simp [List.takeWhile_cons, hf]
            rw [hdwAt, htwAt]
            simp
  | cons m Bt =>
      rw [hB] at hsDW
      refine ⟨m, ?_, ?_⟩
      · unfold rrRot
        rw [hB]
        simp
      · have hAall : ∀ x ∈ s.takeWhile (leP last), leP last x = true :=
          fun x hx => mem_takeWhile_p (leP last) hx
        have hAmlt : ∀ x ∈ s.takeWhile (leP last), leP m x = true := by
          intro x hx
          have hxle : x ≤ last := by simpa [leP] using hAall x hx
          have hlt : last < m := dropWhile_head_gt last hs (by rw [hB]; simp)
          have hxm : x ≤ m := Nat.le_trans hxle (Nat.le_of_lt hlt)
          simp [leP, hxm]
        have hBt : ∀ x ∈ Bt, leP m x = false := by
          intro x hx
          have hlt : m < x := (List.pairwise_cons.mp hsDW).1 x hx
          have hnm : ¬ (x ≤ m) := Nat.not_le.mpr hlt
          simp [leP, hnm]
        have hmm : leP m m = true := by simp [leP]
        have hsEq : s = s.takeWhile (leP last) ++ (m :: Bt) := by
          have h := hsplit
          rw [hB] at h
          exact h.symm
        have hdw : s.dropWhile (leP m) = Bt := by
          rw [hsEq, dropWhile_append_all (leP m) _ (m :: Bt) hAmlt]
          rw [List.dropWhile_cons, if_pos hmm]
          exact dropWhile_eq_self_of_all_false (leP m) hBt
        have hnotlast : leP last m = false := by
          have hlt : last < m := dropWhile_head_gt last hs (by rw [hB]; simp)
          have hnm : ¬ (m ≤ last) := Nat.not_le.mpr hlt
          simp [leP, hnm]
        have htwBt : Bt.takeWhile (leP m) = [] := by
          cases Bt with
          | nil => rfl
          | cons a' as =>
              have hf : leP m a' = false := hBt a' (by simp)
              simp [List.takeWhile_cons, hf]
        have htw : s.takeWhile (leP m) = s.takeWhile (leP last) ++ [m] := by
          rw [hsEq, takeWhile_append_all (leP m) _ (m :: Bt) hAmlt]
          rw [List.takeWhile_cons, if_pos hmm]
          rw [htwBt]
          rw [takeWhile_append_all (leP last) _ (m :: Bt) hAall]
          rw [List.takeWhile_cons, hnotlast]
          simp
        unfold rrRot
        rw [hdw, htw, hB]
        simp [List.append_assoc]

theorem rrRot_perm (last : Ord) (s : List Ord) : (rrRot last s).Perm s := by
  unfold rrRot
  have h := List.perm_append_comm (l₁ := s.takeWhile (leP last)) (l₂ := s.dropWhile (leP last))
  have hsplit := List.takeWhile_append_dropWhile (p := leP last) (l := s)
  exact h.symm.trans (List.Perm.of_eq hsplit)

theorem rrRot_length (last : Ord) (s : List Ord) : (rrRot last s).length = s.length :=
  (rrRot_perm last s).length_eq

theorem head?_some_decomp {α : Type} {l : List α} {m : α} (h : l.head? = some m) :
    l = m :: l.tail := by
  cases l with
  | nil => simp at h
  | cons a t =>
      simp at h
      subst h
      simp

theorem pickSeq_eq_take (s : List Ord) (hs : s.Pairwise (· < ·)) (hne : s ≠ []) :
    ∀ (k : Nat) (last : Ord), k ≤ s.length → pickSeq s k last = (rrRot last s).take k := by
  intro k
  induction k with
  | zero => intro last _; rfl
  | succ k ih =>
      intro last hk
      obtain ⟨m, hhead, hrot⟩ := rrRot_succ s hs hne last
      have hpick : pickRR last s = some m := by
        rw [pickRR_eq_rotation_head]; exact hhead
      have hL : rrRot last s = m :: (rrRot last s).tail := head?_some_decomp hhead
      have hlen : (rrRot last s).length = s.length := rrRot_length last s
      have hk' : k ≤ s.length := by omega
      show pickSeq s (k + 1) last = (rrRot last s).take (k + 1)
      simp only [pickSeq, hpick]
      rw [ih m hk']
      rw [hrot]
      rw [hL]
      rw [List.take_succ_cons]
      congr 1
      have htk : ((rrRot last s).tail).length = (rrRot last s).length - 1 := List.length_tail
      have hle : k ≤ ((rrRot last s).tail).length := by
        rw [htk, hlen]; omega
      exact List.take_append_of_le_length hle

/-- **Round-robin fairness (`sched.pick` cursor)**: on a strictly ascending ready
set, `s.length` picks with the cursor rule visit every ready ordinal once — the
pick sequence is the circular rotation starting just after the cursor. -/
theorem rr_fair (s : List Ord) (hs : s.Pairwise (· < ·)) (hne : s ≠ []) (last : Ord) :
    pickSeq s s.length last = rrRot last s := by
  rw [pickSeq_eq_take s hs hne s.length last (Nat.le_refl _)]
  exact List.take_of_length_le (Nat.le_of_eq (rrRot_length last s))

/-- Every ready ordinal is picked within `s.length` picks. -/
theorem rr_fair_covers (s : List Ord) (hs : s.Pairwise (· < ·)) (hne : s ≠ []) (last : Ord)
    (x : Ord) (hx : x ∈ s) : x ∈ pickSeq s s.length last := by
  rw [rr_fair s hs hne last]
  exact (rrRot_perm last s).mem_iff.mpr hx

/-- The pick is deterministic: same ready list and cursor → same pick. -/
theorem pickRR_deterministic (last : Ord) (s : List Ord) :
    pickRR last s = pickRR last s := rfl

/-- The forced `sched.pick` actor wins when it is ready. -/
theorem pickF_forced (forced : Ord) (last : Ord) (s : List Ord)
    (hpos : forced > 0) (hmem : forced ∈ s) :
    pickF forced last s = some forced := by
  simp [pickF, hpos, hmem]

/-- A forced actor that is not ready falls through to the round-robin rule. -/
theorem pickF_falls_through (forced : Ord) (last : Ord) (s : List Ord)
    (h : ¬ (forced > 0 ∧ forced ∈ s)) :
    pickF forced last s = pickRR last s := by
  simp [pickF, h]

theorem pickF_some_mem (forced : Ord) (last : Ord) (s : List Ord) (m : Ord)
    (h : pickF forced last s = some m) : m ∈ s := by
  unfold pickF at h
  by_cases hc : forced > 0 ∧ forced ∈ s
  · rw [if_pos hc] at h
    simp only [Option.some.injEq] at h
    subst h
    exact hc.2
  · rw [if_neg hc] at h
    exact pickRR_some_mem last s m h

/-- Concrete cursor traces: ready {1,2,3}; cursor 0 → 1,2,3,1; cursor 2 → 3,1,2,3,1. -/
theorem rr_trace_example : pickSeq [1, 2, 3] 4 0 = [1, 2, 3, 1] := by decide

theorem rr_trace_wrap : pickSeq [1, 2, 3] 5 2 = [3, 1, 2, 3, 1] := by decide

/-! ## Pinned `task_prio` vectors (tied to the C source by `diff_task_prio.py`) -/

/-- `comm` bytes padded with NULs to the 16-byte TASK_COMM_LEN. -/
def commBytes (s : List UInt8) : List UInt8 :=
  (s ++ List.replicate 16 (0 : UInt8)).take 16


/-- Pinned `task_prio` vectors: values computed by `formal/diff_task_prio.py` from
the constants in `kernel/arm64/src/detsched2.bpf.c` (fold seeded with
`0x14650fb0739d0383` [the C literal], prime `1099511628211`, mixer
`0xff51afd7ed558ccd`, `>> 33` twice). -/
theorem taskPrio_vec_workload_seed1 :
    taskPrio 1 (commBytes [119, 111, 114, 107, 108, 111, 97, 100, 95, 109, 116]) =
      1862142113866757383 := by decide

theorem taskPrio_vec_workload_seed2 :
    taskPrio 2 (commBytes [119, 111, 114, 107, 108, 111, 97, 100, 95, 109, 116]) =
      7768456984119903713 := by decide

theorem taskPrio_vec_prod_seed42 :
    taskPrio 42 (commBytes [112, 114, 111, 100]) = 3874674630411938143 := by decide

theorem taskPrio_vec_cons1_seed7 :
    taskPrio 7 (commBytes [99, 111, 110, 115, 49]) = 6970681403154689176 := by decide

theorem taskPrio_vec_m0_seed1 :
    taskPrio 1 (commBytes [109, 48]) = 10910181769312465163 := by decide

/-- Bucket index `task_prio & 3` on the pinned vectors (seed changes the bucket:
"prod" with seed 42 lands in 3). -/
theorem prioBucket_vec_prod_seed42 :
    prioBucket 42 (commBytes [112, 114, 111, 100]) = 3 := by decide

theorem prioBucket_vec_workload_seed1 :
    prioBucket 1 (commBytes [119, 111, 114, 107, 108, 111, 97, 100, 95, 109, 116]) = 3 := by decide

theorem prioBucket_vec_workload_seed2 :
    prioBucket 2 (commBytes [119, 111, 114, 107, 108, 111, 97, 100, 95, 109, 116]) = 1 := by decide

end DetsimSchedPick

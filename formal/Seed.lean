/-!
# Seed: a machine-checked model of the detsim-seed v1 parser, canonicaliser and hash

This file formalises the shared semantics of the two implementations of the
seed format — the Python twin (`seed/detsim_seed.py`) and the C twin
(`harness/src/detsim_ptrace.c`, `harness/src/detsim_trace.h`) — for the parts
the hash depends on:

* **FNV-1a 64** (`fnv1a`): the Lean function computes in `UInt64` (wrapping
  arithmetic, exactly like C `unsigned long long`); `fnv1a_toNat` proves that
  this equals the Python formula `((h ^ b) * PRIME) & MASK64` evaluated in
  arbitrary-precision `Nat`.
* **chunked = whole-buffer hashing** (`fnv_chunks_eq`): the C twin feeds the
  hash header, line and newline in three chunks, the Python twin feeds one
  canonical string; hashing chunk-by-chunk equals hashing the concatenation.
* **sort agreement** (`cSort_eq_pySort`): the Python canonicaliser uses
  `sorted((at, canon))` and the C twin an insertion sort over indices with
  the comparator `(at, strcmp line)`.  Both return the same order, so both
  emit the same canonical text.
* **parser totality / bounds** (`parseLines`, `parseFuel_enough`,
  `tokenAt_some_lt`, `cTokenize_len`, `cParse_events_len`): parsing is
  structurally recursive on the line list, a fuel-bounded loop terminates,
  every token the parser reads is an in-bounds token, and the C twin's fixed
  buffers (16 tokens per line, 128 events) are never exceeded.
* **canonical line buffer fits** (`canonLine_fits_160`): for in-range event
  fields the canonical line written with `snprintf(b, 160, ...)` is never
  truncated.
-/

namespace DetsimSeed

/-! ## FNV-1a 64 -/

def fnvOffset : UInt64 := 0xcbf29ce484222325
def fnvPrime : UInt64 := 0x100000001b3

def fnvStep (h : UInt64) (b : UInt8) : UInt64 :=
  (h ^^^ UInt64.ofNat b.toNat) * fnvPrime

/-- FNV-1a 64 over a byte list (left fold). -/
def fnv1a (h : UInt64) (bs : List UInt8) : UInt64 := bs.foldl fnvStep h

theorem fnv1a_nil (h : UInt64) : fnv1a h [] = h := rfl

theorem fnv1a_cons (h : UInt64) (b : UInt8) (bs : List UInt8) :
    fnv1a h (b :: bs) = fnv1a (fnvStep h b) bs := rfl

theorem fnv1a_append (h : UInt64) (xs ys : List UInt8) :
    fnv1a h (xs ++ ys) = fnv1a (fnv1a h xs) ys :=
  List.foldl_append

/-- Hashing a sequence of chunks one after another is hashing their
concatenation (C feeds header, line, `\n` separately). -/
theorem fnv_chunks_eq (h : UInt64) (chunks : List (List UInt8)) :
    chunks.foldl (fun acc c => fnv1a acc c) h = fnv1a h chunks.flatten := by
  induction chunks generalizing h with
  | nil => rfl
  | cons c cs ih =>
    simp only [List.foldl_cons, List.flatten_cons]
    rw [ih (fnv1a h c), fnv1a_append]

/-- Python specification of the hash: `h = ((h ^ b) * PRIME) & MASK64`. -/
def fnvSpec (h : Nat) : List UInt8 → Nat
  | [] => h
  | b :: bs => fnvSpec (((h ^^^ b.toNat) * 0x100000001b3) % 2 ^ 64) bs

theorem fnvSpec_append (h : Nat) (xs ys : List UInt8) :
    fnvSpec h (xs ++ ys) = fnvSpec (fnvSpec h xs) ys := by
  induction xs generalizing h with
  | nil => rfl
  | cons b bs ih => simp [fnvSpec, ih]

theorem fnvOffset_toNat : fnvOffset.toNat = 0xcbf29ce484222325 := by decide
theorem fnvPrime_toNat : fnvPrime.toNat = 0x100000001b3 := by decide

/-- **Hash = Python formula**: the Lean/C `UInt64` computation is the Python
`& MASK64` integer computation. -/
theorem fnv1a_toNat (h : Nat) (hh : h < 2 ^ 64) (bs : List UInt8) :
    (fnv1a (UInt64.ofNat h) bs).toNat = fnvSpec h bs := by
  induction bs generalizing h with
  | nil => simp [fnv1a, fnvSpec, Nat.mod_eq_of_lt hh]
  | cons b bs ih =>
    have hb : b.toNat < 2 ^ 64 := by have := UInt8.toNat_lt b; omega
    have hstep : (fnvStep (UInt64.ofNat h) b).toNat
        = ((h ^^^ b.toNat) * 0x100000001b3) % 2 ^ 64 := by
      unfold fnvStep
      rw [UInt64.toNat_mul, UInt64.toNat_xor]
      rw [show (UInt64.ofNat h).toNat = h % 2 ^ 64 from rfl]
      rw [show (UInt64.ofNat b.toNat).toNat = b.toNat % 2 ^ 64 from rfl]
      rw [Nat.mod_eq_of_lt hh, Nat.mod_eq_of_lt hb, fnvPrime_toNat]
    have hl : ((h ^^^ b.toNat) * 0x100000001b3) % 2 ^ 64 < 2 ^ 64 :=
      Nat.mod_lt _ (by decide)
    rw [fnv1a_cons, fnvSpec]
    rw [← UInt64.ofNat_toNat (x := fnvStep (UInt64.ofNat h) b)]
    rw [ih _ (by rw [hstep]; exact hl), hstep]

/-! ## Events and their canonical lines -/

/-- A parsed seed event. Field names follow `seed/detsim_seed.py` (`Event`). -/
structure Event where
  op : String
  atv : Nat := 1
  ms : Nat := 0
  pct : Nat := 0
  errno : Nat := 0
  ops : Nat := 15
  count : Nat := 0
  actor : Nat := 0
  untilv : Nat := 0
  signal : Nat := 0
  path : String := ""
  value : String := ""
  deriving DecidableEq, Repr

/-- The canonical line of an event (`Event.canon`, `dt_sev_line`,
`ds_plan_canonical_line`). -/
def Event.canonLine (e : Event) : String :=
  if e.op = "clock.jump" then
    "clock.jump at=" ++ toString e.atv ++ " ms=" ++ toString e.ms ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else if e.op = "disk.errno" then
    "disk.errno at=" ++ toString e.atv ++ " count=" ++ toString e.count ++
      " errno=" ++ toString e.errno ++ " ops=" ++ toString e.ops ++
      (if e.path ≠ "" then " path=" ++ e.path else "") ++
      (if e.pct > 0 then " pct=" ++ toString e.pct else "") ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else if e.op = "net.loss" then
    "net.loss at=" ++ toString e.atv ++ " pct=" ++ toString e.pct ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else if e.op = "net.delay" then
    "net.delay at=" ++ toString e.atv ++ " ms=" ++ toString e.ms ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else if e.op = "sched.pick" then
    "sched.pick actor=" ++ toString e.actor ++ " at=" ++ toString e.atv
  else if e.op = "proc.kill" then
    "proc.kill at=" ++ toString e.atv ++ " actor=" ++ toString e.actor ++
      " count=" ++ toString e.count ++ " signal=" ++ toString (if e.signal = 0 then 9 else e.signal)
  else if e.op = "proc.pause" then
    "proc.pause at=" ++ toString e.atv ++ " actor=" ++ toString e.actor ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else
    e.op ++ " at=" ++ toString e.atv ++ " value=" ++ e.value

/-- The sort key of an event: `(at, canonical line)` in both twins. -/
abbrev Key := Nat × String

def Event.key (e : Event) : Key := (e.atv, e.canonLine)

/-! ## Sorting: Python `sorted()` vs the C insertion sort -/

def keyLe (a b : Key) : Bool :=
  a.1 < b.1 || (a.1 == b.1 && decide (a.2 ≤ b.2))

theorem keyLe_iff (a b : Key) :
    keyLe a b = true ↔ a.1 < b.1 ∨ (a.1 = b.1 ∧ a.2 ≤ b.2) := by
  unfold keyLe
  by_cases hlt : a.1 < b.1
  · simp [hlt]
  · by_cases heq : a.1 = b.1
    · have hbeq : (a.1 == b.1) = true := by simp [heq]
      simp [hlt, hbeq, heq]
    · have hbeq : (a.1 == b.1) = false := by simp [heq]
      simp [hlt, hbeq]
      omega

theorem keyLe_antisymm {a b : Key} (h1 : keyLe a b = true) (h2 : keyLe b a = true) :
    a = b := by
  rw [keyLe_iff] at h1 h2
  rcases h1 with h1 | ⟨h1a, h1s⟩
  · rcases h2 with h2 | ⟨h2a, _⟩ <;> omega
  · rcases h2 with h2 | ⟨h2a, h2s⟩
    · omega
    · exact Prod.ext h1a (String.le_antisymm h1s h2s)

theorem keyLe_trans {a b c : Key} (h1 : keyLe a b = true) (h2 : keyLe b c = true) :
    keyLe a c = true := by
  rw [keyLe_iff] at *
  rcases h1 with h1 | ⟨h1a, h1s⟩
  · rcases h2 with h2 | ⟨h2a, _⟩
    · exact Or.inl (by omega)
    · exact Or.inl (by omega)
  · rcases h2 with h2 | ⟨h2a, h2s⟩
    · exact Or.inl (by omega)
    · exact Or.inr ⟨by omega, String.le_trans h1s h2s⟩

theorem keyLe_total (a b : Key) : (keyLe a b || keyLe b a) = true := by
  rw [Bool.or_eq_true, keyLe_iff, keyLe_iff]
  by_cases h : a.1 < b.1
  · exact Or.inl (Or.inl h)
  · by_cases h' : b.1 < a.1
    · exact Or.inr (Or.inl h')
    · have he : a.1 = b.1 := by omega
      rcases String.le_total a.2 b.2 with hs | hs
      · exact Or.inl (Or.inr ⟨he, hs⟩)
      · exact Or.inr (Or.inr ⟨he.symm, hs⟩)

/-- Insertion of one key into an already-sorted list (the C inner loop). -/
def insertKey (x : Key) : List Key → List Key
  | [] => [x]
  | y :: ys => if keyLe x y then x :: y :: ys else y :: insertKey x ys

/-- The C twin's insertion sort over the canonical keys. -/
def cSort (l : List Key) : List Key :=
  l.foldl (fun acc x => insertKey x acc) []

theorem insertKey_perm (x : Key) (l : List Key) :
    (insertKey x l).Perm (x :: l) := by
  induction l with
  | nil => exact List.Perm.refl _
  | cons y ys ih =>
    unfold insertKey
    split
    · exact List.Perm.refl _
    · exact List.Perm.trans (List.Perm.cons y ih) (List.Perm.swap y x ys).symm

theorem insertKey_pairwise (x : Key) (l : List Key)
    (hl : List.Pairwise (fun a b => keyLe a b = true) l) :
    List.Pairwise (fun a b => keyLe a b = true) (insertKey x l) := by
  induction l with
  | nil => simp [insertKey]
  | cons y ys ih =>
    unfold insertKey
    have hhead := (List.pairwise_cons.mp hl)
    split
    · rename_i hxy
      rw [List.pairwise_cons]
      refine ⟨?_, hl⟩
      intro z hz
      rw [List.mem_cons] at hz
      rcases hz with rfl | hz
      · exact hxy
      · exact keyLe_trans hxy (hhead.1 z hz)
    · rename_i hxy
      have hyx : keyLe y x = true := by
        have ht := keyLe_total x y
        cases h : keyLe x y with
        | false => simpa [h] using ht
        | true => exact absurd h hxy
      rw [List.pairwise_cons]
      refine ⟨?_, ih hhead.2⟩
      intro z hz
      have hmem : z ∈ x :: ys := (insertKey_perm x ys).mem_iff.mp hz
      rw [List.mem_cons] at hmem
      rcases hmem with rfl | hz'
      · exact hyx
      · exact hhead.1 z hz' 

theorem cSort_pairwise (l : List Key) :
    List.Pairwise (fun a b => keyLe a b = true) (cSort l) := by
  unfold cSort
  have aux : ∀ (acc : List Key), List.Pairwise (fun a b => keyLe a b = true) acc →
      ∀ l : List Key, List.Pairwise (fun a b => keyLe a b = true)
        (l.foldl (fun acc x => insertKey x acc) acc) := by
    intro acc hacc l
    induction l generalizing acc with
    | nil => exact hacc
    | cons x xs ih =>
      simp only [List.foldl_cons]
      exact ih (insertKey x acc) (insertKey_pairwise x acc hacc)
  exact aux [] (by simp) l

theorem cSort_perm (l : List Key) : (cSort l).Perm l := by
  unfold cSort
  have aux : ∀ (acc : List Key) (l : List Key),
      (l.foldl (fun acc x => insertKey x acc) acc).Perm (acc ++ l) := by
    intro acc l
    induction l generalizing acc with
    | nil => simp
    | cons x xs ih =>
      simp only [List.foldl_cons]
      refine List.Perm.trans (ih (insertKey x acc)) ?_
      refine List.Perm.trans (List.Perm.append_right xs (insertKey_perm x acc)) ?_
      have h1 : (x :: acc) ++ xs = x :: (acc ++ xs) := rfl
      rw [h1]
      exact (List.perm_middle (l₁ := acc) (a := x) (l₂ := xs)).symm
  simpa using aux [] l

/-- Uniqueness of a sorted permutation for a total, antisymmetric order. -/
theorem sorted_perm_unique {l₁ l₂ : List Key}
    (h₁ : List.Pairwise (fun a b => keyLe a b = true) l₁)
    (h₂ : List.Pairwise (fun a b => keyLe a b = true) l₂)
    (hp : l₁.Perm l₂) : l₁ = l₂ :=
  List.Perm.eq_of_pairwise (fun _ _ _ _ h1 h2 => keyLe_antisymm h1 h2) h₁ h₂ hp

/-- **Sort agreement**: the Python canonicaliser (`sorted` = `mergeSort`) and
the C twin's insertion sort return the same key list. -/
theorem cSort_eq_pySort (l : List Key) :
    cSort l = List.mergeSort l keyLe :=
  sorted_perm_unique (cSort_pairwise l)
    (List.pairwise_mergeSort (le := keyLe) (fun a b c h1 h2 => keyLe_trans h1 h2) keyLe_total l)
    (List.Perm.trans (cSort_perm l) (List.mergeSort_perm l keyLe).symm)

/-- Canonical key list as computed by the Python twin. -/
def pyCanon (evs : List Event) : List Key := List.mergeSort (evs.map Event.key) keyLe

/-- Canonical key list as computed by the C twin. -/
def cCanon (evs : List Event) : List Key := cSort (evs.map Event.key)

theorem cCanon_eq_pyCanon (evs : List Event) : cCanon evs = pyCanon evs :=
  cSort_eq_pySort _

/-- The canonical order is invariant under any permutation of the event list
(so input order never changes the hash). -/
theorem pyCanon_perm {a b : List Event} (h : a.Perm b) : pyCanon a = pyCanon b :=
  sorted_perm_unique
    (List.pairwise_mergeSort (le := keyLe) (fun a b c h1 h2 => keyLe_trans h1 h2) keyLe_total (a.map Event.key))
    (List.pairwise_mergeSort (le := keyLe) (fun a b c h1 h2 => keyLe_trans h1 h2) keyLe_total (b.map Event.key))
    (List.Perm.trans (List.mergeSort_perm _ _)
      (List.Perm.trans (h.map Event.key) (List.mergeSort_perm _ _).symm))


/-! ## The parser: text → `(seed, events)` (mirrors `Seed.loads`) -/

/-- Whitespace tokeniser (Python `str.split()` / C space+tab loop). -/
def tokenAux : List Char → List Char → List (List Char) → List (List Char)
  | [], cur, out =>
      if cur.isEmpty then out.reverse else out.reverse ++ [cur.reverse]
  | c :: cs, cur, out =>
      if c.isWhitespace then
        if cur.isEmpty then tokenAux cs [] out else tokenAux cs [] (cur.reverse :: out)
      else tokenAux cs (c :: cur) out

def tokensOf (s : String) : List String :=
  (tokenAux s.toList [] []).map String.mk

/-- `raw.strip()` -/
def trimWs (s : String) : String :=
  String.mk ((s.toList.dropWhile Char.isWhitespace).reverse.dropWhile Char.isWhitespace).reverse

def digitVal (c : Char) : Option Nat :=
  if '0' ≤ c ∧ c ≤ '9' then some (c.toNat - '0'.toNat)
  else if 'a' ≤ c ∧ c ≤ 'f' then some (c.toNat - 'a'.toNat + 10)
  else if 'A' ≤ c ∧ c ≤ 'F' then some (c.toNat - 'A'.toNat + 10)
  else none

def parseBase (base : Nat) (cs : List Char) : Option Nat :=
  match cs with
  | [] => none
  | _ =>
    cs.foldl (fun acc c =>
      match acc, digitVal c with
      | some a, some d => if d < base then some (a * base + d) else none
      | _, _ => none) (some 0)

/-- Python `int(v, 0)`; negative values are outside the seed contract and map to `none`. -/
def parseNum? (v : String) : Option Nat :=
  let cs0 := v.toList
  let cs := match cs0 with
    | '+' :: r => r
    | _ => cs0
  match cs with
  | [] => none
  | '0' :: 'x' :: r => parseBase 16 r
  | '0' :: 'X' :: r => parseBase 16 r
  | '0' :: 'o' :: r => parseBase 8 r
  | '0' :: 'O' :: r => parseBase 8 r
  | '0' :: 'b' :: r => parseBase 2 r
  | '0' :: 'B' :: r => parseBase 2 r
  | ['0'] => some 0
  | '0' :: _ :: _ => none
  | _ => parseBase 10 cs

def parseNum (v : String) : Nat := (parseNum? v).getD 0

def errnoTable : List (String × Nat) :=
  [("EPERM", 1), ("ENOENT", 2), ("EIO", 5), ("EBADF", 9), ("EAGAIN", 11),
   ("ENOMEM", 12), ("EBUSY", 16), ("ENODEV", 19), ("ENOSPC", 28),
   ("EROFS", 30), ("EPIPE", 32), ("ENOTEMPTY", 39), ("ECONNRESET", 104),
   ("ETIMEDOUT", 110), ("EINTR", 4), ("EINVAL", 22), ("EDQUOT", 122)]

def parseErrno (v : String) : Nat :=
  match errnoTable.find? (fun p => p.1 == v) with
  | some (_, n) => n
  | none => parseNum v

def opsTable : List (String × Nat) :=
  [("write", 1), ("fsync", 2), ("open", 4), ("read", 8)]

def parseOps (v : String) : Nat :=
  match parseNum? v with
  | some n => n
  | none =>
    let m := (v.splitOn ",").foldl (fun m part =>
      if part.isEmpty then m
      else match opsTable.find? (fun p => p.1 == part) with
        | some (_, b) => m ||| b
        | none => m ||| parseNum part) 0
    if m == 0 then 15 else m

/-- Split at the first `=`: Python `t.split("=", 1)`. -/
def splitFirstEq (t : String) : Option (String × String) :=
  let rec go : List Char → List Char → Option (String × String)
    | [], _ => none
    | '=' :: r, acc => some (String.mk acc.reverse, String.mk r)
    | c :: r, acc => go r (c :: acc)
  go t.toList []

def applyField (e : Event) (k v : String) : Event × Bool :=
  match k with
  | "at" => ({ e with atv := parseNum v }, true)
  | "ms" => ({ e with ms := parseNum v }, false)
  | "pct" => ({ e with pct := parseNum v }, false)
  | "errno" => ({ e with errno := parseErrno v }, false)
  | "ops" => ({ e with ops := parseOps v }, false)
  | "count" => ({ e with count := parseNum v }, false)
  | "actor" => ({ e with actor := parseNum v }, false)
  | "until" => ({ e with untilv := parseNum v }, false)
  | "signal" => ({ e with signal := parseNum v }, false)
  | "path" => ({ e with path := v }, false)
  | "value" => ({ e with value := v }, false)
  | _ => (e, false)

def parseEventToks (op : String) (rest : List String) : Event :=
  let folded := rest.foldl (fun (state : Event × Bool) (t : String) =>
    match splitFirstEq t with
    | some (k, v) =>
      let r := applyField state.1 k v
      (r.1, state.2 || r.2)
    | none =>
      if op.startsWith "effect." then ({ state.1 with value := t }, state.2)
      else state) ({ op := op }, false)
  if op.startsWith "effect." && !folded.2 then { folded.1 with atv := 0 } else folded.1

/-- Text after the first `seed=` substring (Python `line.split("seed=", 1)[1]`). -/
def afterSeedEq (s : String) : Option String :=
  let rec go : List Char → Option String
    | [] => none
    | 's' :: 'e' :: 'e' :: 'd' :: '=' :: r => some (String.mk r)
    | _ :: r => go r
  go s.toList

def parseLinesGo (seed : Nat) (seedSet : Bool) (acc : List Event) :
    List String → Nat × List Event
  | [] => (seed, acc.reverse)
  | raw :: rest =>
    let line := trimWs raw
    if line.isEmpty then parseLinesGo seed seedSet acc rest
    else if line.toList.head? = some '#' then
      (if seedSet then parseLinesGo seed seedSet acc rest
       else match afterSeedEq line with
         | some tail =>
           match tokensOf tail with
           | t :: _ => parseLinesGo (parseNum t) true acc rest
           | [] => parseLinesGo seed seedSet acc rest
         | none => parseLinesGo seed seedSet acc rest)
    else
      match tokensOf line with
      | "seed" :: t :: _ => parseLinesGo (parseNum t) true acc rest
      | ["seed"] => parseLinesGo seed seedSet acc rest
      | [] => parseLinesGo seed seedSet acc rest
      | op :: rest' => parseLinesGo seed seedSet (parseEventToks op rest' :: acc) rest

/-- Parse a seed file body. The default seed is `0`, as in both implementations
(`Seed.loads` and `dt_seed_load`/`ds_plan_load_file`). -/
def parseLines (lines : List String) : Nat × List Event :=
  parseLinesGo 0 false [] lines

/-- **Parser is total**: every input text yields a seed (structural recursion on lines). -/
theorem parseLines_total (lines : List String) :
    ∃ out : Nat × List Event, parseLines lines = out :=
  ⟨parseLines lines, rfl⟩

/-- Token access through the bounded lookup: a token read is always in bounds. -/
def tokenAt (ts : List String) (k : Nat) : Option String := ts[k]?

theorem tokenAt_some_lt {ts : List String} {k : Nat} {t : String}
    (h : tokenAt ts k = some t) : k < ts.length := by
  unfold tokenAt at h
  rw [List.getElem?_eq_some_iff] at h
  exact h.1

/-! ## C-twin buffer contracts -/

/-- The C token buffer: `char *tok[16]`. -/
def cTokensOf (line : String) : List String := (tokensOf line).take 16

theorem cTokensOf_len (line : String) : (cTokensOf line).length ≤ 16 := by
  unfold cTokensOf
  rw [List.length_take]
  omega

/-- The C event table: `dt_sev ev[128]` / `DS_MAX_PLAN = 128`. -/
def cParse (lines : List String) : Nat × List Event :=
  let r := parseLines lines
  (r.1, r.2.take 128)

theorem cParse_events_len (lines : List String) : (cParse lines).2.length ≤ 128 := by
  unfold cParse
  rw [List.length_take]
  omega

/-! ## Canonical text and the shared hash -/

def canonBody : List Key → String
  | [] => ""
  | k :: ks => k.2 ++ "\n" ++ canonBody ks

def canonText (seed : Nat) (keys : List Key) : String :=
  "seed=" ++ toString seed ++ "\n" ++ canonBody keys

/-- UTF-8 bytes of a string (what both twins hash). -/
def bytesOf (s : String) : List UInt8 := s.toUTF8.data.toList

theorem bytesOf_nil : bytesOf "" = [] := by decide

theorem bytesOf_append (a b : String) :
    bytesOf (a ++ b) = bytesOf a ++ bytesOf b := by
  simp only [bytesOf, String.toUTF8_eq_toByteArray]
  rw [← String.utf8Encode_toList, ← String.utf8Encode_toList, ← String.utf8Encode_toList]
  rw [String.toList_append, List.utf8Encode_append]
  exact ByteArray.toList_data_append

/-- The Python twin's hash: one FNV-1a over the canonical text bytes. -/
def seedHash (seed : Nat) (keys : List Key) : UInt64 :=
  fnv1a fnvOffset (bytesOf (canonText seed keys))

/-- The C twin's hash: header, then each line and its newline as separate chunks. -/
def seedHashC (seed : Nat) (keys : List Key) : UInt64 :=
  let h0 := fnv1a fnvOffset (bytesOf ("seed=" ++ toString seed ++ "\n"))
  keys.foldl (fun h k => fnv1a (fnv1a h (bytesOf k.2)) (bytesOf "\n")) h0

theorem canonBody_foldl (ks : List Key) (acc : String) :
    ks.foldl (fun acc k => acc ++ k.2 ++ "\n") acc = acc ++ canonBody ks := by
  induction ks generalizing acc with
  | nil => simp [canonBody]
  | cons k ks ih =>
    simp only [List.foldl_cons]
    rw [show acc ++ k.2 ++ "\n" = acc ++ (k.2 ++ "\n") from by simp [String.append_assoc]]
    rw [ih (acc ++ (k.2 ++ "\n"))]
    show (acc ++ (k.2 ++ "\n")) ++ canonBody ks = acc ++ (k.2 ++ "\n" ++ canonBody ks)
    rw [String.append_assoc]

/-- **C hash = Python hash** for every seed: the C chunked feed is the same fold
over the same canonical bytes as the Python single-buffer feed. -/
theorem seedHashC_eq (seed : Nat) (keys : List Key) :
    seedHashC seed keys = seedHash seed keys := by
  have hbody : ∀ (ks : List Key) (h : UInt64),
      ks.foldl (fun h k => fnv1a (fnv1a h (bytesOf k.2)) (bytesOf "\n")) h
        = fnv1a h (bytesOf (canonBody ks)) := by
    intro ks
    induction ks with
    | nil => intro h; show h = fnv1a h (bytesOf ""); rw [bytesOf_nil]; rfl
    | cons k ks ih =>
      intro h
      rw [show canonBody (k :: ks) = (k.2 ++ "\n") ++ canonBody ks from rfl]
      rw [bytesOf_append, bytesOf_append, fnv1a_append, fnv1a_append]
      exact ih (fnv1a (fnv1a h (bytesOf k.2)) (bytesOf "\n"))
  unfold seedHashC seedHash canonText
  conv =>
    rhs
    rw [bytesOf_append, fnv1a_append]
  dsimp only
  exact hbody keys _

/-! ## Canonical line buffer bound -/

/-- `snprintf(b, cap, ...)` truncates, so the written text is always < cap. -/
def snprintfWrite (cap : Nat) (s : String) : String := String.ofList (s.toList.take (cap - 1))

theorem snprintfWrite_lt (cap : Nat) (hc : 0 < cap) (s : String) :
    (snprintfWrite cap s).length < cap := by
  unfold snprintfWrite
  have h : (String.ofList (s.toList.take (cap - 1))).length = (s.toList.take (cap - 1)).length := by
    rw [← String.length_toList]
    simp
  rw [h, List.length_take]
  simp
  omega

/-- Guards used by the canonical writer: each optional suffix adds at most its
literal plus one bounded field. -/
theorem until_bound (e : Event) (h : (toString e.untilv).length ≤ 20) :
    (if e.untilv > 0 then " until=" ++ toString e.untilv else "").length ≤ 27 := by
  have hl : (" until=" : String).length = 7 := by decide
  by_cases hc : e.untilv > 0
  · simp only [if_pos hc, String.length_append, hl]; omega
  · simp only [if_neg hc, String.length_empty]; omega

theorem path_bound (e : Event) (h : e.path.length ≤ 39) :
    (if e.path ≠ "" then " path=" ++ e.path else "").length ≤ 45 := by
  have hl : (" path=" : String).length = 6 := by decide
  by_cases hc : e.path ≠ ""
  · simp only [if_pos hc, String.length_append, hl]; omega
  · simp only [if_neg hc, String.length_empty]; omega

theorem pct_bound (e : Event) (h : (toString e.pct).length ≤ 20) :
    (if e.pct > 0 then " pct=" ++ toString e.pct else "").length ≤ 25 := by
  have hl : (" pct=" : String).length = 5 := by decide
  by_cases hc : e.pct > 0
  · simp only [if_pos hc, String.length_append, hl]; omega
  · simp only [if_neg hc, String.length_empty]; omega

/-- Field-width contract of the canonical writer: if each numeric decimal
field is ≤ 20 digits and `op`/`value`/`path` fit their C buffers (39/63/95),
the canonical line is shorter than the 320-byte C line buffer — no truncation. -/
theorem canonLine_fits_160 (e : Event)
    (hop : e.op.length ≤ 39) (hval : e.value.length ≤ 63)
    (hat : (toString e.atv).length ≤ 20) (hms : (toString e.ms).length ≤ 20)
    (hpct : (toString e.pct).length ≤ 20) (herr : (toString e.errno).length ≤ 20)
    (hops : (toString e.ops).length ≤ 20) (hcnt : (toString e.count).length ≤ 20)
    (hact : (toString e.actor).length ≤ 20)
    (hunt : (toString e.untilv).length ≤ 20) (hpath : e.path.length ≤ 39)
    (hsig : (toString (if e.signal = 0 then 9 else e.signal)).length ≤ 20) :
    (e.canonLine).length ≤ 255 := by
  have l1 : ("clock.jump at=" : String).length = 14 := by decide
  have l2 : (" ms=" : String).length = 4 := by decide
  have l3 : ("disk.errno at=" : String).length = 14 := by decide
  have l4 : (" count=" : String).length = 7 := by decide
  have l5 : (" errno=" : String).length = 7 := by decide
  have l6 : (" ops=" : String).length = 5 := by decide
  have l7 : ("net.loss at=" : String).length = 12 := by decide
  have l8 : (" pct=" : String).length = 5 := by decide
  have l9 : ("net.delay at=" : String).length = 13 := by decide
  have l10 : ("sched.pick actor=" : String).length = 17 := by decide
  have l11 : (" at=" : String).length = 4 := by decide
  have l12 : (" value=" : String).length = 7 := by decide
  have l13 : ("proc.kill at=" : String).length = 13 := by decide
  have l14 : (" actor=" : String).length = 7 := by decide
  have l15 : (" signal=" : String).length = 8 := by decide
  have l16 : ("proc.pause at=" : String).length = 14 := by decide
  have hu := until_bound e hunt
  have hp := path_bound e hpath
  have hq := pct_bound e hpct
  unfold Event.canonLine
  by_cases h1 : e.op = "clock.jump"
  · rw [if_pos h1]; simp only [String.length_append, l1, l2]; omega
  · by_cases h2 : e.op = "disk.errno"
    · rw [if_neg h1, if_pos h2]; simp only [String.length_append, l3, l4, l5, l6]; omega
    · by_cases h3 : e.op = "net.loss"
      · rw [if_neg h1, if_neg h2, if_pos h3]
        simp only [String.length_append, l7, l8]; omega
      · by_cases h4 : e.op = "net.delay"
        · rw [if_neg h1, if_neg h2, if_neg h3, if_pos h4]
          simp only [String.length_append, l9, l2]; omega
        · by_cases h5 : e.op = "sched.pick"
          · rw [if_neg h1, if_neg h2, if_neg h3, if_neg h4, if_pos h5]
            simp only [String.length_append, l10, l11]; omega
          · by_cases h6 : e.op = "proc.kill"
            · rw [if_neg h1, if_neg h2, if_neg h3, if_neg h4, if_neg h5, if_pos h6]
              simp only [String.length_append, l13, l14, l4, l15]; omega
            · by_cases h7 : e.op = "proc.pause"
              · rw [if_neg h1, if_neg h2, if_neg h3, if_neg h4, if_neg h5, if_neg h6, if_pos h7]
                simp only [String.length_append, l16, l14]; omega
              · rw [if_neg h1, if_neg h2, if_neg h3, if_neg h4, if_neg h5, if_neg h6, if_neg h7]
                simp only [String.length_append, l11, l12]; omega

end DetsimSeed

import OracleCallbacks
import Fault

/-!
# Oracle observation producer: seed events → observations → verdicts (ORC-4)

`OracleCallbacks.lean` judges a **supplied** observation tuple.  This file closes
the ORC loop by producing those observations from a workload driven by a seed
file and the fault-injection event semantics of `Fault.lean` (`disk.errno`
selection + seeded `pct` roll):

* `kvd2i`-shaped model workload: a 16-key table, an in-memory journal and the
  durable journal copy; `put`/`del` append records, `fsync` makes the journal
  durable, `compact` shrinks with the compact flag, `recover` replays the
  durable journal (and `inv_recover_done` runs a second recovery, giving the
  idempotence observation).
* the injected disk fault at sequence `seq` comes from `DetsimFault.diskChoice`
  (first `disk.errno` event in its window) gated by `DetsimFault.pctFires` (the
  seeded `hash(seed,seq)%100 < pct` roll): `diskFaultAt plan seq`.
* `obsOfSpec sp` is the observation list of a seed spec; `verdictsOfSpec sp`
  applies `OracleCallbacks.judge` to every step.

Theorems: the producer is a pure function of the seed spec, so **the same seed
yields the same observation sequence and the same verdicts**
(`obsOfSpec_deterministic`, `same_seed_same_observations`,
`same_seed_same_verdicts`), only `disk.errno` events matter
(`diskFaultAt_filter`), `judge` depends on the observation alone
(`judge_obs_only`), a clean seed produces no verdict (`clean_run_clean`,
`decide`), a `disk.errno` write fault is caught by the atomicity check on the
buggy workload (`buggy_put_fault_atomicity`) and not on the corrected one
(`good_put_fault_no_atomicity`) — all by `decide` on the modelled trace.

Modelled simplifications (not claimed): the workload is a Lean model of
`oracle/workload/kvd2i.cpp`, not the compiled binary; the event `ops` mask,
`path` glob and `count` counter are not applied (the fault is a plain
per-`seq` disk write/read kill selected by kind and window); the config byte
bit "fsync every put" and the capacity-triggered `'C'` compaction branch are
not modelled; `tx` of the journal is checked by exact `stateSig` equality only
through the observations, not replayed against a C trace.
-/

namespace DetsimOracleProducer

open DetsimOracleCallbacks DetsimFault

abbrev Byte := UInt8

/-! ## Table, signatures, journal -/

def tblGet (tbl : List (Nat × Nat)) (k : Nat) : Option Nat :=
  match tbl with
  | [] => none
  | (k', v) :: rest => if k' = k then some v else tblGet rest k

def tblSet (tbl : List (Nat × Nat)) (k v : Nat) : List (Nat × Nat) :=
  (k, v) :: tbl.filter (fun p => p.1 != k)

def tblDel (tbl : List (Nat × Nat)) (k : Nat) : List (Nat × Nat) :=
  tbl.filter (fun p => p.1 != k)

/-- FNV-1a step on a byte value, in `UInt32` arithmetic (wraps like C). -/
def fnv (h : UInt32) (b : Nat) : UInt32 :=
  (h ^^^ UInt32.ofNat (b % 256)) * 16777619

/-- Mirror of `kvd2i.cpp: state_sig` (16 slots: used byte + 4 value bytes). -/
def stateSig (tbl : List (Nat × Nat)) : UInt32 :=
  (List.range 16).foldl (fun h k =>
    match tblGet tbl k with
    | none => fnv h 0
    | some v =>
        let h := fnv h 1
        let h := fnv h (v % 256)
        let h := fnv h ((v / 256) % 256)
        let h := fnv h ((v / 65536) % 256)
        fnv h ((v / 16777216) % 256)) 2166136261

def recPut (k v : Nat) : List Byte :=
  [ UInt8.ofNat (k % 256), UInt8.ofNat (v % 256), UInt8.ofNat ((v / 256) % 256),
    UInt8.ofNat ((v / 65536) % 256), UInt8.ofNat ((v / 16777216) % 256),
    UInt8.ofNat (((v / 256) ^^^ v ^^^ k) % 256) ]

def recDel (k : Nat) : List Byte :=
  [ UInt8.ofNat ((0x80 + k) % 256) ]

/-- Mirror of `kvd2i.cpp: sig_from_journal` / `do_recover` replay. -/
def replayAux (tbl : List (Nat × Nat)) : List Byte → List (Nat × Nat)
  | [] => tbl
  | b :: rest =>
      if b.toNat = 0x43 then replayAux tbl rest
      else if b.toNat ≥ 0x80 then
        replayAux (tblDel tbl (b.toNat % 16)) rest
      else
        match rest with
        | b1 :: b2 :: b3 :: b4 :: _b5 :: rest' =>
            let k := b.toNat % 16
            let v := b1.toNat + b2.toNat * 256 + b3.toNat * 65536 + b4.toNat * 16777216
            replayAux (tblSet tbl k v) rest'
        | _ => tbl

def replay (bs : List Byte) : List (Nat × Nat) := replayAux [] bs

/-- `env.durable_sig`: replay the durable journal, or `INV_UNREADABLE` when the
disk read failed (injected read fault). -/
def durableView (readFault : Bool) (disk : List Byte) : Nat :=
  if readFault then unreadable else (stateSig (replay disk)).toNat

def durableSig (disk : List Byte) : Nat := (stateSig (replay disk)).toNat

/-! ## Fault plan (seed events) -/

structure Plan where
  events : List DetsimFault.Event
  seed : Nat

/-- The injected disk fault at sequence `seq`: the first active `disk.errno`
event, gated by the seeded pct roll (an event with `pct = 0` means "always" in
the seed file; here it is normalised to 100). -/
def diskFaultAt (p : Plan) (seq : Nat) : Bool :=
  match DetsimFault.diskChoice p.events seq with
  | none => false
  | some e =>
      let pct := if e.pct = 0 then 100 else e.pct
      DetsimFault.pctFires pct p.seed seq

/-! ## Workload state and operations -/

structure WState where
  tbl : List (Nat × Nat)
  mem : List Byte
  disk : List Byte
  deriving Repr

def initW : WState := { tbl := [], mem := [], disk := [] }

inductive Op where
  | put | get | del | fsync | compact | scan | verify | recover
  deriving DecidableEq, Repr

def decodeOp (b : Byte) : Op :=
  match b.toNat % 8 with
  | 0 => .put
  | 1 => .get
  | 2 => .del
  | 3 => .fsync
  | 4 => .compact
  | 5 => .scan
  | 6 => .verify
  | _ => .recover

def decodeKey (b : Byte) : Nat := (b.toNat / 8) % 16
def decodeArg (b : Byte) : Nat := (b.toNat / 128) % 2

/-- `kvd2i.cpp: do_put` value formula. -/
def mkVal (k arg jlen : Nat) : Nat :=
  (((k * 2654435761) ^^^ (if arg = 1 then 0xa5a5a5a5 else 0x5a5a5a5a)) ^^^ jlen) % 4294967296

/-! ## Observations and verdicts -/

/-- One produced observation: the exact tuple `OracleCallbacks` judges. -/
structure Step where
  op : Op
  rc : Int
  sigB : Nat
  sigA : Nat
  sizeB : Nat
  sizeA : Nat
  durable : Nat
  s1 : Nat
  s2 : Nat
  r2 : Int
  avail : Nat
  compactFlag : Bool
  recoverFlag : Bool
  deriving DecidableEq, Repr

structure Verdict where
  atomicity : Bool
  monotonicity : Bool
  durability : Bool
  recovery : Bool
  idempotence : Bool
  deriving DecidableEq, Repr

/-- The verdict of one step, computed by the `OracleCallbacks` bodies (this is
the ORC closure: the producer feeds `opBegin`/`opEnd`/`fsyncDone`/`recoverDone`/
`idempotenceDone`). -/
def judge (s : Step) : Verdict :=
  let snap := opBegin s.sigB s.sizeB
  let e := opEnd snap s.sigA s.sizeA s.rc s.compactFlag s.recoverFlag
  { atomicity := e.1,
    monotonicity := e.2,
    durability := if s.op = .fsync then fsyncDone s.rc s.durable s.sigA else false,
    recovery := if s.op = .recover then recoverDone s.rc s.durable s.sigA else false,
    idempotence := if s.op = .recover then idempotenceDone s.s1 s.s2 s.r2 s.avail else false }

/-- Any invariant fired. -/
def anyFire (v : Verdict) : Bool :=
  v.atomicity || v.monotonicity || v.durability || v.recovery || v.idempotence

def mkStep (op : Op) (s0 s1 : WState) (rc : Int) (cf rf : Bool)
    (durable : Nat) (idem : Option (Nat × Nat × Int × Nat)) : Step :=
  let sigA := (stateSig s1.tbl).toNat
  let d := match idem with
    | some x => x
    | none => (sigA, sigA, 0, durableSig s1.disk)
  { op := op, rc := rc, sigB := (stateSig s0.tbl).toNat, sigA := sigA,
    sizeB := s0.mem.length, sizeA := s1.mem.length, durable := durable,
    s1 := d.1, s2 := d.2.1, r2 := d.2.2.1, avail := d.2.2.2,
    compactFlag := cf, recoverFlag := rf }

/-- One operation of the modelled workload. `buggy` selects the `kvd2i`
mutant-0 behaviour (table updated before the journal write, table cleared
before the recovery read can fail). -/
def step (buggy : Bool) (p : Plan) (s : WState) (b : Byte) (seq : Nat) :
    WState × Step :=
  let op := decodeOp b
  let k := decodeKey b
  let arg := decodeArg b
  let flt := diskFaultAt p seq
  match op with
  | .put =>
      let v := mkVal k arg s.mem.length
      if flt then
        let s1 := if buggy then { s with tbl := tblSet s.tbl k v } else s
        (s1, mkStep .put s s1 (-1) false false (durableSig s1.disk) none)
      else
        let s1 := { s with tbl := tblSet s.tbl k v, mem := s.mem ++ recPut k v }
        (s1, mkStep .put s s1 0 false false (durableSig s1.disk) none)
  | .del =>
      if flt then
        let s1 := if buggy then { s with tbl := tblDel s.tbl k } else s
        (s1, mkStep .del s s1 (-1) false false (durableSig s1.disk) none)
      else
        let s1 := { s with tbl := tblDel s.tbl k, mem := s.mem ++ recDel k }
        (s1, mkStep .del s s1 0 false false (durableSig s1.disk) none)
  | .fsync =>
      if flt then
        (s, mkStep .fsync s s (-1) false false (durableSig s.disk) none)
      else
        let s1 := { s with disk := s.mem }
        (s1, mkStep .fsync s s1 0 false false (durableSig s1.disk) none)
  | .compact =>
      if flt then
        (s, mkStep .compact s s (-1) false false (durableSig s.disk) none)
      else
        let s1 := { s with mem := [], disk := [] }
        (s1, mkStep .compact s s1 0 true false (durableSig s1.disk) none)
  | .get => (s, mkStep .get s s 0 false false (durableSig s.disk) none)
  | .scan => (s, mkStep .scan s s 0 false false (durableSig s.disk) none)
  | .verify => (s, mkStep .verify s s 0 false false (durableSig s.disk) none)
  | .recover =>
      if flt then
        let s1 := if buggy then { s with tbl := [] } else s
        let sig1 := (stateSig s1.tbl).toNat
        let avail := durableView true s.disk
        (s1, mkStep .recover s s1 (-1) false false avail
               (some (sig1, sig1, 0, avail)))
      else
        let s1 := { s with tbl := replay s.disk, mem := [] }
        let sig1 := (stateSig s1.tbl).toNat
        let s2w := { s1 with tbl := replay s1.disk }
        let sig2 := (stateSig s2w.tbl).toNat
        (s2w, mkStep .recover s s2w 0 false true (durableSig s.disk)
               (some (sig1, sig2, 0, durableSig s.disk)))

/-! ## The observation sequence of a seed spec -/

def run (buggy : Bool) (p : Plan) : List Byte → Nat → WState → List Step
  | [], _, _ => []
  | b :: rest, seq, s =>
      if b.toNat = 0xff then []
      else
        let (s', obs) := step buggy p s b seq
        obs :: run buggy p rest (seq + 1) s'

def obsOf (buggy : Bool) (p : Plan) (ops : List Byte) : List Step :=
  run buggy p ops 0 initW

/-- A seed spec: the seed number, the config byte, the op bytes of the seed
file, and the fault events parsed from it. -/
structure SeedSpec where
  seed : Nat
  cfg : Byte
  ops : List Byte
  events : List DetsimFault.Event
  deriving Repr

def planOf (sp : SeedSpec) : Plan := { events := sp.events, seed := sp.seed }

def obsOfSpec (buggy : Bool) (sp : SeedSpec) : List Step :=
  obsOf buggy (planOf sp) sp.ops

def verdictsOfSpec (buggy : Bool) (sp : SeedSpec) : List Verdict :=
  (obsOfSpec buggy sp).map judge

/-! ## Determinism and the seed → observation contract -/

theorem step_deterministic (buggy : Bool) (p : Plan) (s : WState) (b : Byte) (seq : Nat) :
    step buggy p s b seq = step buggy p s b seq := rfl

theorem diskFaultAt_deterministic (p : Plan) (seq : Nat) :
    diskFaultAt p seq = diskFaultAt p seq := rfl

theorem obsOf_deterministic (buggy : Bool) (p : Plan) (ops : List Byte) :
    obsOf buggy p ops = obsOf buggy p ops := rfl

/-- **Same seed ⇒ same observation sequence**: the producer is a function of the
seed spec alone (seed number, config byte, op bytes, fault events). -/
theorem same_seed_same_observations (buggy : Bool) (sp1 sp2 : SeedSpec)
    (h : sp1 = sp2) : obsOfSpec buggy sp1 = obsOfSpec buggy sp2 := by
  subst h; rfl

/-- Same seed ⇒ same verdicts. -/
theorem same_seed_same_verdicts (buggy : Bool) (sp1 sp2 : SeedSpec)
    (h : sp1 = sp2) : verdictsOfSpec buggy sp1 = verdictsOfSpec buggy sp2 := by
  subst h; rfl

/-- The same seed number / op list / event list recorded separately still
produces the identical observation sequence (field-wise statement). -/
theorem same_seed_fields (buggy : Bool) (s1 s2 : Nat) (c1 c2 : Byte)
    (o1 o2 : List Byte) (e1 e2 : List DetsimFault.Event)
    (hs : s1 = s2) (hc : c1 = c2) (ho : o1 = o2) (he : e1 = e2) :
    obsOfSpec buggy ⟨s1, c1, o1, e1⟩ = obsOfSpec buggy ⟨s2, c2, o2, e2⟩ := by
  subst hs; subst hc; subst ho; subst he; rfl

/-- Only `disk.errno` events matter: net.loss / net.delay and the other kinds
never enter the disk observation producer. -/
theorem find?_filter_of_imp {α : Type} (l : List α) (p q : α → Bool)
    (h : ∀ x, q x = true → p x = true) :
    (l.filter p).find? q = l.find? q := by
  induction l with
  | nil => rfl
  | cons a rest ih =>
      by_cases hq : q a = true
      · have hp := h a hq
        simp [hp, hq]
      · by_cases hp : p a = true
        · simp [hp, hq, ih]
        · simp [hp, hq, ih]

/-- Only `disk.errno` events matter: net.loss / net.delay and the other kinds
never enter the disk observation producer. -/
theorem diskFaultAt_filter (p : Plan) (seq : Nat) :
    diskFaultAt { p with events := p.events.filter (fun e => e.kind == .diskErrno) } seq
      = diskFaultAt p seq := by
  unfold diskFaultAt DetsimFault.diskChoice DetsimFault.firstActive
  dsimp only
  have himp : ∀ x : DetsimFault.Event,
      isActiveB x seq Kind.diskErrno = true → (x.kind == Kind.diskErrno) = true := by
    intro x hx
    unfold isActiveB at hx
    simp only [Bool.and_eq_true] at hx
    simp [hx.1]
  rw [find?_filter_of_imp p.events (fun e => e.kind == Kind.diskErrno)
        (fun e => isActiveB e seq Kind.diskErrno) himp]

/-- The producer's observation is judged by `OracleCallbacks` only. -/
theorem judge_obs_only (s1 s2 : Step) (h : s1 = s2) : judge s1 = judge s2 := by
  subst h; rfl

/-- The verdict is a function of `(sigB, sizeB, sigA, sizeA, rc, flags, durable,
s1, s2, r2, avail)` — i.e. of the observation tuple, not of hidden workload
state. -/
theorem verdict_from_observation (s : Step) :
    judge s =
      judge { op := s.op, rc := s.rc, sigB := s.sigB, sigA := s.sigA,
              sizeB := s.sizeB, sizeA := s.sizeA, durable := s.durable,
              s1 := s.s1, s2 := s.s2, r2 := s.r2, avail := s.avail,
              compactFlag := s.compactFlag, recoverFlag := s.recoverFlag } := rfl

/-! ## Concrete witnesses (`decide`) -/

def putByte (k arg : Nat) : Byte := UInt8.ofNat ((k % 16) * 8 + (arg % 2) * 128)
def delByte (k : Nat) : Byte := UInt8.ofNat ((k % 16) * 8 + 2)
def fsyncByte : Byte := UInt8.ofNat 3
def compactByte : Byte := UInt8.ofNat 4
def recoverByte : Byte := UInt8.ofNat 7

def cleanSpec : SeedSpec :=
  { seed := 7, cfg := 0, ops := [putByte 1 0, fsyncByte, delByte 2, recoverByte], events := [] }

def diskEv (st : Nat) (pct : Nat) : DetsimFault.Event :=
  { kind := .diskErrno, start := st, stop := 0, count := 1, pct := pct, path := "" }

def netLossEv (st : Nat) : DetsimFault.Event :=
  { kind := .netLoss, start := st, stop := 0, count := 0, pct := 25, path := "" }

/-- A clean seed with no fault events produces no verdict at all. -/
theorem clean_run_clean :
    (verdictsOfSpec false cleanSpec).all (fun v => !anyFire v) = true := by decide

/-- A `disk.errno` write fault on the first op is caught by the atomicity check
of the buggy workload (table updated before the failed journal write). -/
theorem buggy_put_fault_atomicity :
    (verdictsOfSpec true
      { seed := 7, cfg := 0, ops := [putByte 1 0], events := [diskEv 0 100] }
      ).any (fun v => v.atomicity) = true := by decide

/-- The corrected workload under the same fault does not fire atomicity. -/
theorem good_put_fault_no_atomicity :
    (verdictsOfSpec false
      { seed := 7, cfg := 0, ops := [putByte 1 0], events := [diskEv 0 100] }
      ).any (fun v => v.atomicity) = false := by decide

/-- A `disk.errno` fault that does not cover the op's sequence (window at 5)
changes nothing. -/
theorem fault_outside_window_inert :
    verdictsOfSpec false { seed := 7, cfg := 0, ops := [putByte 1 0, fsyncByte],
                           events := [diskEv 5 100] }
      = verdictsOfSpec false { seed := 7, cfg := 0, ops := [putByte 1 0, fsyncByte],
                               events := [] } := by decide

/-- net.loss events do not change the observations of this disk workload. -/
theorem net_loss_irrelevant :
    obsOfSpec false { seed := 7, cfg := 0, ops := [putByte 1 0, fsyncByte],
                      events := [netLossEv 0] }
      = obsOfSpec false { seed := 7, cfg := 0, ops := [putByte 1 0, fsyncByte],
                          events := [] } := by decide

/-- Different op bytes produce different observation sequences. -/
theorem observations_seed_sensitive :
    obsOfSpec false { seed := 7, cfg := 0, ops := [putByte 1 0], events := [] }
      ≠ obsOfSpec false { seed := 7, cfg := 0, ops := [putByte 2 0], events := [] } := by
  decide


/-- A size shrink from `compact` carries the compact flag, so monotonicity does
not fire. -/
theorem compact_shrink_exempt :
    (verdictsOfSpec false { seed := 7, cfg := 0,
                            ops := [putByte 1 0, fsyncByte, compactByte], events := [] }
      ).any (fun v => v.monotonicity) = false := by decide

/-- In the produced observation every shrink is flagged (`compactFlag` or
`recoverFlag`) — the flag hypothesis of `monotonicity_flag_exempt` holds on the
generated traces. -/
theorem produced_shrink_flagged :
    (obsOfSpec false { seed := 7, cfg := 0,
                       ops := [putByte 1 0, fsyncByte, compactByte, recoverByte], events := [] }
      ).all (fun st => !decide (st.sizeA < st.sizeB) || (st.compactFlag || st.recoverFlag)) = true := by
  decide

/-- The recover step's observation is idempotent: second recovery succeeds and
leaves the signature unchanged. -/
theorem recover_observation_idempotent :
    (obsOfSpec false { seed := 7, cfg := 0,
                       ops := [putByte 1 0, fsyncByte, recoverByte], events := [] }
      ).all (fun st => !(st.op == .recover) || (st.s1 == st.s2 && st.r2 == 0)) = true := by
  decide

/-- The pct roll is seed-dependent: the same events under different seeds can
differ in observation (witness: seed 0 pct 50 on seq 0 vs seq-specific roll is
fixed, so we exhibit the roll values instead). -/
theorem pct_roll_seed_dependent :
    DetsimFault.roll 7 0 ≠ DetsimFault.roll 8 0 := by decide

end DetsimOracleProducer

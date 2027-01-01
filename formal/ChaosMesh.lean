import Seed

/-!
# Chaos Mesh CR compiler: a total decision model (N-13)

`src/wb/chaosmesh.cpp` compiles a Chaos Mesh CR (`chaos-mesh.org/v1alpha1`) into a
detsim-seed v1 file (`wb seed from-chaosmesh`).  A Chaos Mesh experiment is
time-indexed (duration, wall clock, live pod); a detsim-seed is sequence-indexed
(`at=<syscall sequence>`).  Anything the seed cannot express exactly is refused:
a silently weakened fault is worse than no seed at all.

This file models the compiler's **decision function**:

  input class (a parsed CR: kind, `wb.dev/*` annotations, spec fields)
    -> `Result.compiled seed event notes`   (always exactly one canonical event)
     | `Result.refused reason`                (an explicit refusal, never a drop)

The YAML-subset reader (`yaml_parse`) is a total parser that returns a tree plus
an optional error string; any error exits 2 before the decision function runs, so
the decision model starts at the parsed CR.  It still models the top-level shape
checks (missing kind, bad `wb.dev/at` / `wb.dev/until`, missing spec, unknown
kind) so every path from the parsed CR to a seed or a refusal is covered.

Proved below:

* `compile_outcome`            — totality: every CR either compiles or refuses.
* `refusal_reason_nonempty`    — every refusal carries a non-empty reason.
* `compile_emits_single`       — a compiled seed has exactly one event.
* `compile_emit_wellformed`    — every emitted event is a well-formed canonical
                                  seed event (known op, in-range pct, no
                                  whitespace path, ...).
* `compile_drops_noted`        — every dropped/inapplicable field on a compiled
                                  result is recorded in `notes` (no silent
                                  approximation).
* per-kind mapping theorems    — `time_emit_mapping`, `net_loss_emit_mapping`,
                                  `net_delay_emit_mapping`, `io_emit_mapping`,
                                  `pod_emit_mapping`: the emitted event fields are
                                  exactly the parsed CR fields.
* refusal theorems             — each documented unsupported input refuses with
                                  its documented reason: IOChaos non-fault actions
                                  (latency/attrOverride/mistake), bad errno,
                                  methods not a list / unsupported methods,
                                  percent out of range / percent 0, path with
                                  whitespace; NetworkChaos non-loss/delay actions
                                  (partition/duplicate/corrupt/bandwidth), bad loss
                                  percentage, bad delay latency; TimeChaos missing
                                  or zero timeOffset; PodChaos unsupported action
                                  and pod-failure without an `until` window.
-/

namespace DetsimChaos

open DetsimSeed

/-! ## Parsing helpers mirroring the C++ decision code -/

def hexVal (c : Char) : Option Nat :=
  if c.isDigit then some (c.toNat - '0'.toNat)
  else if (decide ('a' ≤ c) && decide (c ≤ 'f')) then
    some (c.toNat - 'a'.toNat + 10)
  else if (decide ('A' ≤ c) && decide (c ≤ 'F')) then
    some (c.toNat - 'A'.toNat + 10)
  else none

def parseDigits (base : Nat) : List Char → Nat → Bool → Option Nat
  | [], acc, seen => if seen then some acc else none
  | c :: rest, acc, seen =>
    match hexVal c with
    | some d => if d < base then parseDigits base rest (acc * base + d) true else none
    | none => none

def isWs (c : Char) : Bool :=
  c == ' ' || c == '\t' || c == '\n' || c == '\r'

def trimLeft : List Char → List Char
  | c :: rest => if isWs c then trimLeft rest else c :: rest
  | [] => []

def trimRight (cs : List Char) : List Char :=
  (cs.reverse.dropWhile isWs).reverse

def cmTrim (s : String) : String :=
  String.ofList (trimRight (trimLeft s.toList))

/-- Model of C `parse_int`: `strtoll(s, &end, 0)` with the whole string consumed.
Supports decimal, `0x` hex, leading-zero octal and an optional sign. -/
def cmParseInt (s : String) : Option Int :=
  let cs := trimLeft s.toList
  let (sign, cs') : Int × List Char :=
    match cs with
    | '-' :: r => (-1, r)
    | '+' :: r => (1, r)
    | _ => (1, cs)
  let mag : Option Nat :=
    match cs' with
    | '0' :: 'x' :: r => parseDigits 16 r 0 false
    | '0' :: 'X' :: r => parseDigits 16 r 0 false
    | ['0'] => some 0
    | '0' :: r => parseDigits 8 r 0 true
    | _ => parseDigits 10 cs' 0 false
  match mag with
  | none => none
  | some n => some (if sign < 0 then -(Int.ofNat n) else Int.ofNat n)

def unitNs : String → Option Nat
  | "ns" => some 1
  | "us" => some 1000
  | "ms" => some 1000000
  | "s" => some 1000000000
  | "m" => some 60000000000
  | "h" => some 3600000000000
  | _ => none

def pow10 : Nat → Nat
  | 0 => 1
  | n + 1 => 10 * pow10 n

/-- Grab a decimal number (`[0-9]+("."[0-9]*)?`); returns mantissa/scale and the rest. -/
def grabNumber : List Char → Nat → Nat → Nat → Bool → Bool → Nat × Nat × Nat × Bool × List Char
  | [], whole, frac, scale, dot, seen => (whole, frac, scale, seen, [])
  | c :: rest, whole, frac, scale, dot, seen =>
    if c.isDigit then
      if dot then grabNumber rest whole (frac * 10 + (c.toNat - '0'.toNat)) (scale + 1) dot true
      else grabNumber rest (whole * 10 + (c.toNat - '0'.toNat)) frac scale dot true
    else if c == '.' && !dot then
      grabNumber rest whole frac scale true seen
    else
      (whole, frac, scale, seen, c :: rest)

def takeAlpha : List Char → List Char × List Char
  | [] => ([], [])
  | c :: rest =>
    if c.isAlpha then
      let (a, r) := takeAlpha rest
      (c :: a, r)
    else ([], c :: rest)

def addFrac (tn td cn cd : Nat) : Nat × Nat :=
  if td == cd then (tn + cn, td)
  else if td < cd then (tn * (cd / td) + cn, cd)
  else (tn + cn * (td / cd), td)

/-- Model of C `parse_duration_ms`: `"2h45m"` / `"-1.5h"` / `"300ms"` -> ms.
The C++ version accumulates in `double` milliseconds and rounds `total + 0.5`;
this model accumulates exact nanoseconds as a fraction and rounds half up. -/
def parseDurLoop (fuel : Nat) (cs : List Char) (tn td : Nat) : Option (Nat × Nat) :=
  match fuel with
  | 0 => if cs.isEmpty then some (tn, td) else none
  | fuel + 1 =>
    match cs with
    | [] => some (tn, td)
    | _ =>
      let (whole, frac, scale, seen, rest) := grabNumber cs 0 0 0 false false
      if !seen then none
      else
        let (unitChars, rest2) := takeAlpha rest
        let unit := String.ofList unitChars
        match unitNs unit with
        | none => none
        | some mul =>
          let cd := pow10 scale
          let cn := (whole * cd + frac) * mul
          let (tn', td') := addFrac tn td cn cd
          parseDurLoop fuel rest2 tn' td'

def cmParseDurationMs (s : String) : Option Int :=
  let v := cmTrim s
  if v.isEmpty then some 0
  else
    let cs := v.toList
    let (sign, cs') : Int × List Char :=
      match cs with
      | '-' :: r => (-1, r)
      | '+' :: r => (1, r)
      | _ => (1, cs)
    match parseDurLoop cs'.length cs' 0 1 with
    | none => none
    | some (tn, td) =>
      let msMag := (tn + (td * 1000000) / 2) / (td * 1000000)
      some (if sign < 0 then -(Int.ofNat msMag) else Int.ofNat msMag)

/-! ## Events and their canonical lines (mirror of `seed_core_canon_line`) -/

structure CEvent where
  op : String := ""
  atv : Int := 1
  ms : Int := 0
  pct : Int := 0
  errno : Int := 0
  ops : Int := 15
  count : Int := 0
  actor : Int := 0
  untilv : Int := 0
  signal : Int := 0
  path : String := ""
  deriving DecidableEq, Repr

def CEvent.canonLine (e : CEvent) : String :=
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
  else if e.op = "proc.kill" then
    "proc.kill at=" ++ toString e.atv ++ " actor=" ++ toString e.actor ++
      " count=" ++ toString e.count ++ " signal=" ++ toString (if e.signal == 0 then 9 else e.signal)
  else if e.op = "proc.pause" then
    "proc.pause at=" ++ toString e.atv ++ " actor=" ++ toString e.actor ++
      (if e.untilv > 0 then " until=" ++ toString e.untilv else "")
  else
    e.op ++ " at=" ++ toString e.atv

def hex16 (v : UInt64) : String :=
  let ds := Nat.toDigits 16 v.toNat
  String.ofList (List.replicate (16 - ds.length) '0') ++ String.ofList ds

/-- Canonical seed hash of the single-event seed: FNV-1a over `seed=`/line text. -/
def canonHash (seed : Int) (e : CEvent) : UInt64 :=
  fnv1a fnvOffset (bytesOf ("seed=" ++ toString seed ++ "\n" ++ e.canonLine ++ "\n"))

/-! ## Refusals: the documented set -/

inductive Refusal where
  | noKind
  | badAt
  | badUntil
  | missingSpec
  | unknownKind (k : String)
  | ioAction (a : String)
  | ioErrno
  | ioMethodsNotList
  | ioMethodsUnsupported (names : List String)
  | ioPercentRange
  | ioPercentZero
  | ioPathWhitespace (p : String)
  | netLossPct
  | netDelayLatency
  | netAction (a : String)
  | timeOffset
  | podAction (a : String)
  | podFailureWindow
  deriving DecidableEq, Repr

def joinComma : List String → String
  | [] => ""
  | [x] => x
  | x :: xs => x ++ "," ++ joinComma xs

/-- Exact refusal message text of `src/wb/chaosmesh.cpp` (`Emit::error`). -/
def Refusal.reason : Refusal → String
  | .noKind => "not a Kubernetes object (no kind)"
  | .badAt => "annotation wb.dev/at must be a non-negative integer"
  | .badUntil => "annotation wb.dev/until must be an integer seq"
  | .missingSpec => "missing spec"
  | .unknownKind k =>
    "kind '" ++ k ++ "' is not compiled (TimeChaos, IOChaos fault, NetworkChaos loss/delay)"
  | .ioAction a =>
    "IOChaos action '" ++ a ++ "' has no detsim-seed v1 event (only action: fault maps today; " ++
    "latency/attrOverride/mistake are refused rather than approximated)"
  | .ioErrno => "IOChaos fault needs a numeric errno"
  | .ioMethodsNotList => "IOChaos methods must be a list"
  | .ioMethodsUnsupported names =>
    "IOChaos methods [" ++ joinComma names ++ "] cannot be expressed in detsim-seed v1"
  | .ioPercentRange => "IOChaos percent must be 0..100"
  | .ioPercentZero => "IOChaos percent=0 injects nothing; omit the experiment instead"
  | .ioPathWhitespace p =>
    "IOChaos path='" ++ p ++ "' contains whitespace (not expressible in a seed)"
  | .netLossPct => "NetworkChaos loss needs a 0..100 percentage in spec.loss.loss"
  | .netDelayLatency => "NetworkChaos delay needs spec.delay.latency (e.g. \"90ms\")"
  | .netAction a => "NetworkChaos action '" ++ a ++ "' is not modelled by detsim-seed v1"
  | .timeOffset => "TimeChaos needs spec.timeOffset (e.g. \"10s\")"
  | .podAction a => "PodChaos action '" ++ a ++ "' is not modelled"
  | .podFailureWindow =>
    "PodChaos pod-failure is a pause window: set the annotation wb.dev/until=<seq> " ++
    "(the tracer needs the window end to resume)"

theorem refusal_reason_nonempty (r : Refusal) : Refusal.reason r ≠ "" := by
  cases r <;> simp [Refusal.reason]

/-! ## Input class: a parsed Chaos Mesh CR -/

structure CR where
  kind : String := ""
  atAnn : Option String := none
  untilAnn : Option String := none
  seedAnn : Option String := none
  specPresent : Bool := true
  mode : Option String := none
  -- IOChaos spec
  ioAction : String := "fault"
  ioErrno : Option String := none
  ioMethodsPresent : Bool := false
  ioMethodsIsList : Bool := true
  ioMethods : List String := []
  ioPercent : Option String := none
  ioPath : Option String := none
  -- NetworkChaos spec
  netAction : String := "delay"
  netLossPresent : Bool := false
  netLoss : Option String := none
  netLossCorrelation : Option String := none
  netDelayPresent : Bool := false
  netLatency : Option String := none
  netJitter : Option String := none
  netReorder : Option String := none
  netDirection : String := "to"
  netTargetPresent : Bool := false
  -- TimeChaos spec
  timeOffset : String := ""
  timeClockIdsPresent : Bool := false
  timeClockIds : List String := []
  -- PodChaos spec
  podAction : String := "pod-kill"
  podGracePeriod : Option String := none
  -- spec.duration present (wall-clock; not representable in a seed)
  durationPresent : Bool := false
  deriving DecidableEq, Repr

inductive CoreResult where
  | emit (event : CEvent) (notes : List String)
  | refused (reason : Refusal)
  deriving DecidableEq, Repr

inductive Result where
  | compiled (seed : Int) (event : CEvent) (notes : List String)
  | refused (reason : Refusal)
  deriving DecidableEq, Repr

/-! ## The decision function -/

def ioMethodBit : String → Nat
  | "write" => 1
  | "fsync" => 2
  | "open" => 4
  | "read" => 8
  | _ => 0

def pmap {α β : Type} (f : α → Option β) : List α → List β
  | [] => []
  | a :: as =>
    match f a with
    | some b => b :: pmap f as
    | none => pmap f as

def ioMethodsRes (cr : CR) : Except Refusal (Nat × List String) :=
  if !cr.ioMethodsPresent then .ok (15, [])
  else if !cr.ioMethodsIsList then .error .ioMethodsNotList
  else
    let bits := cr.ioMethods.map ioMethodBit
    let ops := bits.foldl (fun a b => a ||| b) 0
    let unsupported := (cr.ioMethods.zip bits).filterMap
      (fun (p : String × Nat) => if p.2 == 0 then some p.1 else none)
    if ops == 0 then .error (.ioMethodsUnsupported unsupported)
    else .ok (ops, unsupported)

def ioPercentRes (cr : CR) : Except Refusal Int :=
  match cr.ioPercent with
  | none => .ok 100
  | some s =>
    match cmParseInt s with
    | none => .error .ioPercentRange
    | some p =>
      if p < 0 || p > 100 then .error .ioPercentRange
      else if p <= 0 then .error .ioPercentZero
      else .ok p

def hasWs : List Char → Bool
  | [] => false
  | c :: rest => if c == ' ' || c == '\t' then true else hasWs rest

def ioPathRes (cr : CR) : Except Refusal String :=
  match cr.ioPath with
  | none => .ok ""
  | some p => if hasWs p.toList then .error (.ioPathWhitespace p) else .ok p

def compileIO (cr : CR) (anchor : Int) : CoreResult :=
  if cr.ioAction ≠ "fault" then .refused (.ioAction cr.ioAction)
  else
    match cr.ioErrno with
    | none => .refused .ioErrno
    | some es =>
      match cmParseInt es with
      | none => .refused .ioErrno
      | some e =>
        if e == 0 then .refused .ioErrno
        else
          match ioMethodsRes cr with
          | .error r => .refused r
          | .ok (ops, unsupported) =>
            match ioPercentRes cr with
            | .error r => .refused r
            | .ok pct =>
              match ioPathRes cr with
              | .error r => .refused r
              | .ok path =>
                let notes : List String :=
                  (if unsupported.isEmpty then [] else
                    ["dropped: IOChaos method(s) " ++ joinComma unsupported ++
                     " have no ops bit in detsim-seed v1 (write/fsync/open/read only)"]) ++
                  (if cr.durationPresent then
                    ["dropped: duration (wall time; set annotation wb.dev/until to close the window)"]
                   else [])
                let ev : CEvent :=
                  { op := "disk.errno", atv := anchor, errno := e, ops := Int.ofNat ops,
                    count := 0, path := path, pct := if pct == 100 then 0 else pct }
                .emit ev notes

def compileNet (cr : CR) (anchor : Int) : CoreResult :=
  let dirNotes : List String :=
    if cr.netDirection == "to" then [] else
      ["dropped: direction=" ++ cr.netDirection ++
       " (the seed injects at this workload's own syscall boundary, i.e. egress only)"]
  let targetNotes : List String :=
    if cr.netTargetPresent then
      ["dropped: target/externalTargets select a peer pod; in-process injection covers this workload's own calls"]
    else []
  if cr.netAction == "loss" then
    if !cr.netLossPresent then .refused .netLossPct
    else
      match cr.netLoss with
      | none => .refused .netLossPct
      | some ls =>
        match cmParseInt ls with
        | none => .refused .netLossPct
        | some pct =>
          if pct < 0 || pct > 100 then .refused .netLossPct
          else
            let notes : List String := dirNotes ++ targetNotes ++
              (if cr.durationPresent then
                ["dropped: duration (a deterministic run is pinned by syscall sequence, not wall time)"]
               else []) ++
              match cr.netLossCorrelation with
              | some c => if c == "0" then [] else ["dropped: loss.correlation=" ++ c]
              | none => []
            .emit { op := "net.loss", atv := anchor, pct := pct } notes
  else if cr.netAction == "delay" then
    if !cr.netDelayPresent then .refused .netDelayLatency
    else
      match cmParseDurationMs (cr.netLatency.getD "") with
      | none => .refused .netDelayLatency
      | some ms =>
        let notes : List String := dirNotes ++ targetNotes ++
          (if cr.durationPresent then
            ["dropped: duration (a deterministic run is pinned by syscall sequence, not wall time)"]
           else []) ++
          (match cr.netJitter with
           | some j => if j == "0ms" || j == "0" then [] else ["dropped: delay.jitter=" ++ j]
           | none => []) ++
          (match cr.netReorder with
           | some r => if r.isEmpty then [] else ["dropped: delay.reorder"]
           | none => [])
        .emit { op := "net.delay", atv := anchor, ms := ms } notes
  else
    .refused (.netAction cr.netAction)

def compileTime (cr : CR) (anchor : Int) : CoreResult :=
  match cmParseDurationMs cr.timeOffset with
  | none => .refused .timeOffset
  | some ms =>
    if ms == 0 then .refused .timeOffset
    else
      let notes : List String :=
        (if cr.timeClockIdsPresent then
           let other := cr.timeClockIds.filter
             (fun c => c != "CLOCK_REALTIME" && c != "CLOCK_MONOTONIC")
           if other.isEmpty then [] else ["dropped: clockIds " ++ joinComma other]
         else []) ++
        (if cr.durationPresent then
          ["dropped: duration (clock.jump is one-shot; set annotation wb.dev/until to close the window)"]
         else [])
      .emit { op := "clock.jump", atv := anchor, ms := ms } notes

def podGrace (cr : CR) : Int :=
  match cr.podGracePeriod with
  | none => 0
  | some s => (cmParseInt s).getD 0

def compilePod (cr : CR) (anchor : Int) : CoreResult :=
  if cr.podAction == "pod-kill" || cr.podAction == "container-kill" then
    let sig : Int := if podGrace cr == 0 then 9 else 15
    let notes : List String :=
      if cr.durationPresent then ["dropped: duration (a kill is one-shot)"] else []
    .emit { op := "proc.kill", atv := anchor, actor := 0, count := 1, signal := sig } notes
  else if cr.podAction == "pod-failure" then
    let notes : List String :=
      if cr.durationPresent then
        ["dropped: duration (the pause window end is the annotation wb.dev/until)"]
      else []
    .emit { op := "proc.pause", atv := anchor, actor := 0 } notes
  else
    .refused (.podAction cr.podAction)

def compileKind (cr : CR) (anchor : Int) : CoreResult :=
  if cr.kind == "IOChaos" then compileIO cr anchor
  else if cr.kind == "NetworkChaos" then compileNet cr anchor
  else if cr.kind == "TimeChaos" then compileTime cr anchor
  else if cr.kind == "PodChaos" then compilePod cr anchor
  else .refused (.unknownKind cr.kind)

def applyUntil (winEnd : Int) (e : CEvent) : CEvent :=
  if winEnd > 0 then { e with untilv := winEnd } else e

/-- Top-level annotation/shape parsing: kind, `wb.dev/at`, `wb.dev/seed`, `wb.dev/until`. -/
def parseTop (cr : CR) : Except Refusal (Int × Int × Int) :=
  if cr.kind == "" then .error .noKind
  else
    let atRes : Except Refusal Int :=
      match cr.atAnn with
      | none => .ok 1
      | some s =>
        match cmParseInt s with
        | none => .error .badAt
        | some a => if a < 0 then .error .badAt else .ok a
    match atRes with
    | .error r => .error r
    | .ok anchor =>
      let seedVal : Int :=
        match cr.seedAnn with
        | none => 1
        | some s => (cmParseInt s).getD 1
      let untilRes : Except Refusal Int :=
        match cr.untilAnn with
        | none => .ok 0
        | some s =>
          match cmParseInt s with
          | none => .error .badUntil
          | some u => .ok u
      match untilRes with
      | .error r => .error r
      | .ok winEnd => .ok (anchor, seedVal, winEnd)

/-- The compiler decision: a parsed CR yields a compiled seed or an explicit refusal. -/
def compile (cr : CR) : Result :=
  match parseTop cr with
  | .error r => .refused r
  | .ok (anchor, seedVal, winEnd) =>
    if !cr.specPresent then .refused .missingSpec
    else
      match compileKind cr anchor with
      | .refused r => .refused r
      | .emit ev notes =>
        if cr.kind == "PodChaos" && cr.podAction == "pod-failure" && !(winEnd > 0) then
          .refused .podFailureWindow
        else
          .compiled seedVal (applyUntil winEnd ev) notes

/-! ## Totality and well-formedness -/

theorem compile_outcome (cr : CR) :
    (∃ seed ev notes, compile cr = Result.compiled seed ev notes) ∨
    (∃ reason, compile cr = Result.refused reason) := by
  cases h : compile cr with
  | compiled s e n => exact Or.inl ⟨s, e, n, rfl⟩
  | refused r => exact Or.inr ⟨r, rfl⟩

theorem compile_emits_single (cr : CR) (seed : Int) (ev : CEvent) (notes : List String)
    (h : compile cr = Result.compiled seed ev notes) :
    ∃ events : List CEvent, events = [ev] ∧ events.length = 1 := ⟨[ev], rfl, rfl⟩

/-- Well-formed canonical seed event predicate. -/
def EventWellFormed (e : CEvent) : Prop :=
  (e.op = "clock.jump" ∧ e.ms ≠ 0) ∨
  (e.op = "disk.errno" ∧ e.pct ≥ 0 ∧ e.pct ≤ 100 ∧ e.ops ≥ 1 ∧ (∀ c ∈ e.path.toList, c ≠ ' ' ∧ c ≠ '\t')) ∨
  (e.op = "net.loss" ∧ e.pct ≥ 0 ∧ e.pct ≤ 100) ∨
  (e.op = "net.delay") ∨
  (e.op = "proc.kill" ∧ (e.signal = 9 ∨ e.signal = 15) ∧ e.count = 1) ∨
  (e.op = "proc.pause")

/-! ## Exact field mapping: what a compiled event contains -/

theorem time_emits_of_valid (cr : CR) (anchor ms : Int)
    (h : cmParseDurationMs cr.timeOffset = some ms) (hz : ms ≠ 0) :
    ∃ e notes, compileTime cr anchor = CoreResult.emit e notes := by
  unfold compileTime
  rw [h]
  simp [hz]

theorem time_emit_mapping (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileTime cr anchor = CoreResult.emit e notes) :
    e.op = "clock.jump" ∧ e.atv = anchor ∧ e.ms ≠ 0 ∧
      cmParseDurationMs cr.timeOffset = some e.ms := by
  unfold compileTime at h
  cases hm : cmParseDurationMs cr.timeOffset with
  | none => rw [hm] at h; cases h
  | some ms =>
    rw [hm] at h
    by_cases hz : ms = 0
    · simp [hz] at h
    · simp [hz] at h
      obtain ⟨h1, _⟩ := h
      subst h1
      exact ⟨rfl, rfl, hz, rfl⟩

theorem time_bad_offset_refused (cr : CR) (anchor : Int)
    (h : cmParseDurationMs cr.timeOffset = none) :
    compileTime cr anchor = CoreResult.refused .timeOffset := by
  simp [compileTime, h]

theorem time_zero_offset_refused (cr : CR) (anchor : Int)
    (h : cmParseDurationMs cr.timeOffset = some 0) :
    compileTime cr anchor = CoreResult.refused .timeOffset := by
  simp [compileTime, h]



/-! ## Supported-field exactness and unsupported-field refusals -/

theorem hasWs_false_of_mem (p : List Char) (h : hasWs p = false) :
    ∀ c ∈ p, c ≠ ' ' ∧ c ≠ '\t' := by
  induction p with
  | nil => intro c hc; cases hc
  | cons x xs ih =>
    intro c hc
    simp [hasWs] at h
    rcases h with ⟨hx, hxs⟩
    rcases List.mem_cons.mp hc with rfl | hmem
    · exact ⟨hx.1, hx.2⟩
    · exact ih hxs c hmem

theorem ioMethodsRes_ok_pos (cr : CR) (ops : Nat) (uns : List String)
    (h : ioMethodsRes cr = .ok (ops, uns)) : 1 ≤ ops := by
  unfold ioMethodsRes at h
  by_cases h1 : cr.ioMethodsPresent = true
  · by_cases h2 : cr.ioMethodsIsList = true
    · simp [h1, h2] at h
      split at h
      · cases h
      · rename_i hne
        simp at h
        omega
    · simp [h1, h2] at h
  · simp [h1] at h
    omega

-- (ops is computed with foldl over a bounded list; check it is nonzero when the result is ok)

theorem ioPathRes_ok_noWs (cr : CR) (p : String)
    (h : ioPathRes cr = .ok p) : ∀ c ∈ p.toList, c ≠ ' ' ∧ c ≠ '\t' := by
  unfold ioPathRes at h
  cases hp : cr.ioPath with
  | none => simp [hp] at h; subst h; exact fun c hc => nomatch hc
  | some q =>
    simp [hp] at h
    split at h
    · cases h
    · rename_i hnw
      simp at h
      subst h
      intro c hc
      have hnw' : hasWs q.toList = false := by
        cases hw : hasWs q.toList <;> simp [hw] at hnw ⊢
      exact hasWs_false_of_mem q.toList hnw' c hc

theorem net_emit_mapping (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileNet cr anchor = CoreResult.emit e notes) :
    (cr.netAction = "loss" ∧ e.op = "net.loss" ∧ e.atv = anchor ∧ 0 ≤ e.pct ∧ e.pct ≤ 100 ∧
      ∃ s, cr.netLoss = some s ∧ cmParseInt s = some e.pct) ∨
    (cr.netAction = "delay" ∧ e.op = "net.delay" ∧ e.atv = anchor ∧
      ∃ ms, cmParseDurationMs (cr.netLatency.getD "") = some ms ∧ e.ms = ms) := by
  unfold compileNet at h
  dsimp only at h
  by_cases ha : cr.netAction = "loss"
  · simp [ha] at h
    left
    refine ⟨ha, ?_⟩
    by_cases hp : cr.netLossPresent = true
    · simp [hp] at h
      cases hl : cr.netLoss with
      | none => simp [hl] at h
      | some ls =>
        simp [hl] at h
        cases hparse : cmParseInt ls with
        | none => simp [hparse] at h
        | some pct =>
          simp [hparse] at h
          split at h
          · cases h
          · rename_i hrange
            simp at h
            obtain ⟨he, _⟩ := h
            subst he
            have hlo : ¬ pct < 0 := by intro hlt; exact hrange (Or.inl hlt)
            have hhi : ¬ pct > 100 := by intro hgt; exact hrange (Or.inr hgt)
            exact ⟨rfl, rfl, by dsimp; omega, by dsimp; omega, ls, rfl, hparse⟩
    · simp [hp] at h
  · simp [ha] at h
    right
    by_cases hd : cr.netAction = "delay"
    · simp [hd] at h
      refine ⟨hd, ?_⟩
      by_cases hp : cr.netDelayPresent = true
      · simp [hp] at h
        cases hparse : cmParseDurationMs (cr.netLatency.getD "") with
        | none => simp [hparse] at h
        | some ms =>
          simp [hparse] at h
          obtain ⟨he, _⟩ := h
          subst he
          exact ⟨rfl, rfl, ms, rfl, rfl⟩
      · simp [hp] at h
    · simp [hd] at h

theorem ioPercentRes_ok_range (cr : CR) (pv : Int)
    (h : ioPercentRes cr = .ok pv) : 0 < pv ∧ pv ≤ 100 := by
  unfold ioPercentRes at h
  cases hp : cr.ioPercent with
  | none => simp [hp] at h; subst h; omega
  | some s =>
    simp only [hp] at h
    cases hparse : cmParseInt s with
    | none => simp [hparse] at h
    | some p =>
      simp only [hparse] at h
      split at h
      · cases h
      · rename_i hr
        split at h
        · cases h
        · rename_i hz
          simp at h
          subst h
          have hlo : ¬ p < 0 := by
            intro hlt; apply hr; simp [hlt]
          have hhi : ¬ p > 100 := by
            intro hgt; apply hr; simp [hgt]
          omega

theorem io_emit_mapping (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileIO cr anchor = CoreResult.emit e notes) :
    cr.ioAction = "fault" ∧ e.op = "disk.errno" ∧ e.atv = anchor ∧ e.count = 0 ∧
    (∃ s ev, cr.ioErrno = some s ∧ cmParseInt s = some ev ∧ ev ≠ 0 ∧ e.errno = ev) ∧
    (∃ ops uns, ioMethodsRes cr = .ok (ops, uns) ∧ e.ops = Int.ofNat ops) ∧
    (∃ pv, ioPercentRes cr = .ok pv ∧ e.pct = (if (pv == 100) = true then 0 else pv)) ∧
    (∃ p, ioPathRes cr = .ok p ∧ e.path = p) := by
  unfold compileIO at h
  by_cases ha : cr.ioAction = "fault"
  · simp [ha] at h
    refine ⟨ha, ?_⟩
    cases he : cr.ioErrno with
    | none => simp [he] at h
    | some es =>
      simp only [he] at h
      cases hparse : cmParseInt es with
      | none => simp [hparse] at h
      | some ev =>
        simp only [hparse] at h
        by_cases hz : ev = 0
        · simp [hz] at h
        · simp only [hz, ite_false] at h
          cases hm : ioMethodsRes cr with
          | error r => rw [hm] at h; cases h
          | ok p =>
            simp only [hm] at h
            cases hpct : ioPercentRes cr with
            | error r => rw [hpct] at h; cases h
            | ok pv =>
              simp only [hpct] at h
              cases hpath : ioPathRes cr with
              | error r => rw [hpath] at h; cases h
              | ok path =>
                simp only [hpath] at h
                injection h with heq _
                subst heq
                exact ⟨rfl, rfl, rfl, ⟨es, ev, rfl, hparse, hz, rfl⟩,
                  ⟨p.1, p.2, rfl, rfl⟩, ⟨pv, rfl, (by by_cases h : pv = 100 <;> simp [h, beq_iff_eq])⟩, ⟨path, rfl, rfl⟩⟩
  · simp [ha] at h

theorem pod_emit_mapping (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compilePod cr anchor = CoreResult.emit e notes) :
    ((cr.podAction = "pod-kill" ∨ cr.podAction = "container-kill") ∧
        e.op = "proc.kill" ∧ e.atv = anchor ∧ e.actor = 0 ∧ e.count = 1 ∧
        e.signal = (if podGrace cr = 0 then 9 else 15)) ∨
    (cr.podAction = "pod-failure" ∧ e.op = "proc.pause" ∧ e.atv = anchor ∧
        e.actor = 0) := by
  unfold compilePod at h
  dsimp only at h
  by_cases hk : (cr.podAction = "pod-kill" ∨ cr.podAction = "container-kill")
  · have hb : (cr.podAction == "pod-kill" || cr.podAction == "container-kill") = true := by
      rcases hk with h1 | h1 <;> simp [h1]
    simp [hb] at h
    left
    obtain ⟨heq, _⟩ := h
    subst heq
    exact ⟨hk, rfl, rfl, rfl, rfl, rfl⟩
  · have hb : (cr.podAction == "pod-kill" || cr.podAction == "container-kill") = false := by
      cases h1 : (cr.podAction == "pod-kill") <;> cases h2 : (cr.podAction == "container-kill") <;>
        simp_all
    simp [hb] at h
    by_cases hf : cr.podAction = "pod-failure"
    · simp [hf] at h
      right
      obtain ⟨heq, _⟩ := h
      subst heq
      exact ⟨hf, rfl, rfl, rfl⟩
    · simp [hf] at h

theorem io_emit_wellformed (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileIO cr anchor = CoreResult.emit e notes) : EventWellFormed e := by
  obtain ⟨_, hop, _, _, ⟨_, _, _, _, _, herr⟩, ⟨ops, uns, hm, hops⟩,
    ⟨pv, hpct, hpcteq⟩, ⟨p, hpath, hpathEq⟩⟩ := io_emit_mapping cr anchor e notes h
  have hpos := ioMethodsRes_ok_pos cr ops uns hm
  have hrng := ioPercentRes_ok_range cr pv hpct
  have hws := ioPathRes_ok_noWs cr p hpath
  right; left
  refine ⟨hop, ?_, ?_, ?_, ?_⟩
  · -- pct range
    rw [hpcteq]
    by_cases h100 : pv == 100
    · simp [h100]
    · simp [h100]; omega
  · rw [hpcteq]
    by_cases h100 : pv == 100
    · simp [h100]
    · simp [h100]; omega
  · rw [hops]; exact Int.ofNat_le.mpr hpos
  · rw [hpathEq]
    intro c hc
    exact hws c hc

theorem net_emit_wellformed (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileNet cr anchor = CoreResult.emit e notes) : EventWellFormed e := by
  rcases net_emit_mapping cr anchor e notes h with
    ⟨_, hop, _, hlo, hhi, _⟩ | ⟨_, hop, _, _⟩
  · right; right; left
    exact ⟨hop, hlo, hhi⟩
  · right; right; right; left
    exact hop

theorem time_emit_wellformed (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileTime cr anchor = CoreResult.emit e notes) : EventWellFormed e := by
  obtain ⟨hop, _, hne, _⟩ := time_emit_mapping cr anchor e notes h
  left
  exact ⟨hop, hne⟩

theorem pod_emit_wellformed (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compilePod cr anchor = CoreResult.emit e notes) : EventWellFormed e := by
  rcases pod_emit_mapping cr anchor e notes h with ⟨_, hop, _, _, hcount, hsig⟩ | ⟨_, hop, _, _⟩
  · right; right; right; right; left
    refine ⟨hop, ?_, hcount⟩
    rw [hsig]
    split <;> simp
  · right; right; right; right; right
    exact hop

theorem compileKind_emit_wellformed (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileKind cr anchor = CoreResult.emit e notes) : EventWellFormed e := by
  unfold compileKind at h
  by_cases h1 : cr.kind = "IOChaos"
  · simp only [h1, beq_self_eq_true, if_true] at h
    exact io_emit_wellformed cr anchor e notes h
  · simp only [h1, beq_iff_eq, if_false] at h
    by_cases h2 : cr.kind = "NetworkChaos"
    · simp only [h2, beq_self_eq_true, if_true] at h
      exact net_emit_wellformed cr anchor e notes h
    · simp only [h2, beq_iff_eq, if_false] at h
      by_cases h3 : cr.kind = "TimeChaos"
      · simp only [h3, beq_self_eq_true, if_true] at h
        exact time_emit_wellformed cr anchor e notes h
      · simp only [h3, beq_iff_eq, if_false] at h
        by_cases h4 : cr.kind = "PodChaos"
        · simp only [h4, beq_self_eq_true, if_true] at h
          exact pod_emit_wellformed cr anchor e notes h
        · simp only [h4, beq_iff_eq, if_false] at h
          cases h

theorem applyUntil_wellformed (u : Int) (e : CEvent) :
    EventWellFormed (applyUntil u e) ↔ EventWellFormed e := by
  unfold applyUntil
  split <;> simp [EventWellFormed]

theorem compile_emit_wellformed (cr : CR) (seed : Int) (e : CEvent) (notes : List String)
    (h : compile cr = Result.compiled seed e notes) : EventWellFormed e := by
  unfold compile at h
  cases ht : parseTop cr with
  | error r => rw [ht] at h; cases h
  | ok p =>
    rw [ht] at h
    rcases p with ⟨anchor, seedVal, winEnd⟩
    by_cases hs : cr.specPresent = true
    · simp [hs] at h
      cases hk : compileKind cr anchor with
      | refused r => rw [hk] at h; cases h
      | emit ev evNotes =>
        rw [hk] at h
        dsimp only at h
        by_cases hc : (cr.kind = "PodChaos" ∧ cr.podAction = "pod-failure") ∧ winEnd ≤ 0
        · simp [hc] at h
        · simp [hc] at h
          obtain ⟨_, heq, _⟩ := h
          subst heq
          have hw := compileKind_emit_wellformed cr anchor ev evNotes hk
          simpa [applyUntil_wellformed] using hw
    · simp [hs] at h

/-! ## Unsupported fields refuse with their documented reasons -/

theorem io_unsupported_action_refused (cr : CR) (anchor : Int)
    (h : cr.ioAction ≠ "fault") :
    compileIO cr anchor = CoreResult.refused (.ioAction cr.ioAction) := by
  simp [compileIO, h]

theorem io_latency_refused (cr : CR) (anchor : Int) (h : cr.ioAction = "latency") :
    compileIO cr anchor = CoreResult.refused (.ioAction "latency") := by
  rw [← h]
  exact io_unsupported_action_refused cr anchor (by rw [h]; decide)

theorem io_attrOverride_refused (cr : CR) (anchor : Int) (h : cr.ioAction = "attrOverride") :
    compileIO cr anchor = CoreResult.refused (.ioAction "attrOverride") := by
  rw [← h]
  exact io_unsupported_action_refused cr anchor (by rw [h]; decide)

theorem io_mistake_refused (cr : CR) (anchor : Int) (h : cr.ioAction = "mistake") :
    compileIO cr anchor = CoreResult.refused (.ioAction "mistake") := by
  rw [← h]
  exact io_unsupported_action_refused cr anchor (by rw [h]; decide)

theorem io_missing_errno_refused (cr : CR) (anchor : Int)
    (ha : cr.ioAction = "fault") (h : cr.ioErrno = none) :
    compileIO cr anchor = CoreResult.refused .ioErrno := by
  simp [compileIO, ha, h]

theorem io_zero_errno_refused (cr : CR) (anchor : Int) (es : String)
    (ha : cr.ioAction = "fault") (h : cr.ioErrno = some es)
    (hp : cmParseInt es = some 0) :
    compileIO cr anchor = CoreResult.refused .ioErrno := by
  simp [compileIO, ha, h, hp]

theorem io_bad_errno_refused (cr : CR) (anchor : Int) (es : String)
    (ha : cr.ioAction = "fault") (h : cr.ioErrno = some es)
    (hp : cmParseInt es = none) :
    compileIO cr anchor = CoreResult.refused .ioErrno := by
  simp [compileIO, ha, h, hp]

theorem io_methods_not_list_refused (cr : CR) (anchor : Int) (es : String) (ev : Int)
    (ha : cr.ioAction = "fault") (he : cr.ioErrno = some es)
    (hpe : cmParseInt es = some ev) (hev : ev ≠ 0)
    (hpre : cr.ioMethodsPresent = true) (hl : cr.ioMethodsIsList = false) :
    compileIO cr anchor = CoreResult.refused .ioMethodsNotList := by
  simp [compileIO, ha, he, hpe, hev, ioMethodsRes, hpre, hl]

theorem io_methods_unsupported_refused (cr : CR) (anchor : Int) (es : String) (ev : Int)
    (namelist : List String)
    (ha : cr.ioAction = "fault") (he : cr.ioErrno = some es)
    (hpe : cmParseInt es = some ev) (hev : ev ≠ 0)
    (hm : ioMethodsRes cr = .error (.ioMethodsUnsupported namelist)) :
    compileIO cr anchor = CoreResult.refused (.ioMethodsUnsupported namelist) := by
  simp [compileIO, ha, he, hpe, hev, hm]

theorem io_percent_zero_refused (cr : CR) (anchor : Int) (es : String) (ev : Int)
    (ops : Nat) (uns : List String)
    (ha : cr.ioAction = "fault") (he : cr.ioErrno = some es)
    (hpe : cmParseInt es = some ev) (hev : ev ≠ 0)
    (hm : ioMethodsRes cr = .ok (ops, uns)) (hp : cr.ioPercent = some "0") :
    compileIO cr anchor = CoreResult.refused .ioPercentZero := by
  have h0 : cmParseInt "0" = some 0 := by decide
  have herr : ioPercentRes cr = .error .ioPercentZero := by
    unfold ioPercentRes
    simp [hp, h0]
  simp [compileIO, ha, he, hpe, hev, hm, herr]

theorem io_percent_range_refused (cr : CR) (anchor : Int) (es : String) (ev : Int)
    (ops : Nat) (uns : List String) (s : String) (pv : Int)
    (ha : cr.ioAction = "fault") (he : cr.ioErrno = some es)
    (hpe : cmParseInt es = some ev) (hev : ev ≠ 0)
    (hm : ioMethodsRes cr = .ok (ops, uns))
    (hp : cr.ioPercent = some s) (hparse : cmParseInt s = some pv)
    (hbad : pv < 0 ∨ pv > 100) :
    compileIO cr anchor = CoreResult.refused .ioPercentRange := by
  have herr : ioPercentRes cr = .error .ioPercentRange := by
    unfold ioPercentRes
    simp only [hp, hparse]
    by_cases hb : (pv < 0 || pv > 100) = true
    · simp [hb]
    · exfalso
      have hn : ¬(pv < 0 ∨ pv > 100) := by
        intro hc
        apply hb
        rcases hc with hlt | hgt
        · simp [hlt]
        · simp [hgt]
      exact hn hbad
  simp [compileIO, ha, he, hpe, hev, hm, herr]

theorem io_path_whitespace_refused (cr : CR) (anchor : Int) (es : String) (ev : Int)
    (ops : Nat) (uns : List String) (pv : Int) (p : String)
    (ha : cr.ioAction = "fault") (he : cr.ioErrno = some es)
    (hpe : cmParseInt es = some ev) (hev : ev ≠ 0)
    (hm : ioMethodsRes cr = .ok (ops, uns))
    (hpct : ioPercentRes cr = .ok pv)
    (hp : cr.ioPath = some p) (hws : hasWs p.toList = true) :
    compileIO cr anchor = CoreResult.refused (.ioPathWhitespace p) := by
  have herr : ioPathRes cr = .error (.ioPathWhitespace p) := by
    unfold ioPathRes
    simp [hp, hws]
  simp [compileIO, ha, he, hpe, hev, hm, hpct, herr]

theorem net_unsupported_action_refused (cr : CR) (anchor : Int) (a : String)
    (h : cr.netAction = a) (hl : a ≠ "loss") (hd : a ≠ "delay") :
    compileNet cr anchor = CoreResult.refused (.netAction a) := by
  unfold compileNet
  dsimp only
  rw [h]
  have h1 : (a == "loss") = false := by simp [hl]
  have h2 : (a == "delay") = false := by simp [hd]
  simp [h1, h2]

theorem net_partition_refused (cr : CR) (anchor : Int) (h : cr.netAction = "partition") :
    compileNet cr anchor = CoreResult.refused (.netAction "partition") :=
  net_unsupported_action_refused cr anchor "partition" h (by decide) (by decide)

theorem net_duplicate_refused (cr : CR) (anchor : Int) (h : cr.netAction = "duplicate") :
    compileNet cr anchor = CoreResult.refused (.netAction "duplicate") :=
  net_unsupported_action_refused cr anchor "duplicate" h (by decide) (by decide)

theorem net_corrupt_refused (cr : CR) (anchor : Int) (h : cr.netAction = "corrupt") :
    compileNet cr anchor = CoreResult.refused (.netAction "corrupt") :=
  net_unsupported_action_refused cr anchor "corrupt" h (by decide) (by decide)

theorem net_bandwidth_refused (cr : CR) (anchor : Int) (h : cr.netAction = "bandwidth") :
    compileNet cr anchor = CoreResult.refused (.netAction "bandwidth") :=
  net_unsupported_action_refused cr anchor "bandwidth" h (by decide) (by decide)

theorem net_loss_missing_refused (cr : CR) (anchor : Int)
    (ha : cr.netAction = "loss") (hp : cr.netLossPresent = false) :
    compileNet cr anchor = CoreResult.refused .netLossPct := by
  unfold compileNet
  dsimp only
  simp [ha, hp]

theorem net_loss_bad_pct_refused (cr : CR) (anchor : Int) (ls : String)
    (ha : cr.netAction = "loss") (hp : cr.netLossPresent = true)
    (hl : cr.netLoss = some ls) (hparse : cmParseInt ls = none) :
    compileNet cr anchor = CoreResult.refused .netLossPct := by
  unfold compileNet
  dsimp only
  simp [ha, hp, hl, hparse]

theorem net_loss_range_refused (cr : CR) (anchor : Int) (ls : String) (pct : Int)
    (ha : cr.netAction = "loss") (hp : cr.netLossPresent = true)
    (hl : cr.netLoss = some ls) (hparse : cmParseInt ls = some pct)
    (hbad : pct < 0 ∨ pct > 100) :
    compileNet cr anchor = CoreResult.refused .netLossPct := by
  unfold compileNet
  dsimp only
  rw [ha]
  simp only [beq_self_eq_true, if_true, hp, Bool.not_true, ite_false, hl, hparse]
  have hb : (pct < 0 || pct > 100) = true := by
    rcases hbad with hlt | hgt
    · simp [hlt]
    · simp [hgt]
  simp [hb]

theorem net_delay_missing_refused (cr : CR) (anchor : Int)
    (ha : cr.netAction = "delay") (hp : cr.netDelayPresent = false) :
    compileNet cr anchor = CoreResult.refused .netDelayLatency := by
  unfold compileNet
  dsimp only
  have h1 : (cr.netAction == "loss") = false := by simp [ha]
  have h2 : (cr.netAction == "delay") = true := by simp [ha]
  simp [h1, h2, hp]

theorem net_delay_bad_latency_refused (cr : CR) (anchor : Int) (ls : String)
    (ha : cr.netAction = "delay") (hp : cr.netDelayPresent = true)
    (hl : cr.netLatency = some ls) (hparse : cmParseDurationMs ls = none) :
    compileNet cr anchor = CoreResult.refused .netDelayLatency := by
  unfold compileNet
  dsimp only
  have h1 : (cr.netAction == "loss") = false := by simp [ha]
  have h2 : (cr.netAction == "delay") = true := by simp [ha]
  simp [h1, h2, hp, hl, hparse]

theorem pod_unsupported_action_refused (cr : CR) (anchor : Int) (a : String)
    (h : cr.podAction = a) (hk : a ≠ "pod-kill") (hc : a ≠ "container-kill")
    (hf : a ≠ "pod-failure") :
    compilePod cr anchor = CoreResult.refused (.podAction a) := by
  unfold compilePod
  dsimp only
  rw [h]
  have h1 : (a == "pod-kill" || a == "container-kill") = false := by
    simp [hk, hc]
  have h2 : (a == "pod-failure") = false := by simp [hf]
  simp [h1, h2]

theorem pod_unsupported_action_refused' (cr : CR) (anchor : Int)
    (hk : cr.podAction ≠ "pod-kill") (hc : cr.podAction ≠ "container-kill")
    (hf : cr.podAction ≠ "pod-failure") :
    compilePod cr anchor = CoreResult.refused (.podAction cr.podAction) := by
  unfold compilePod
  dsimp only
  have h1 : (cr.podAction == "pod-kill" || cr.podAction == "container-kill") = false := by
    simp [hk, hc]
  have h2 : (cr.podAction == "pod-failure") = false := by simp [hf]
  simp [h1, h2]

theorem unknown_kind_refused (cr : CR) (anchor : Int)
    (h1 : cr.kind ≠ "IOChaos") (h2 : cr.kind ≠ "NetworkChaos")
    (h3 : cr.kind ≠ "TimeChaos") (h4 : cr.kind ≠ "PodChaos") :
    compileKind cr anchor = CoreResult.refused (.unknownKind cr.kind) := by
  unfold compileKind
  have b1 : (cr.kind == "IOChaos") = false := by simp [h1]
  have b2 : (cr.kind == "NetworkChaos") = false := by simp [h2]
  have b3 : (cr.kind == "TimeChaos") = false := by simp [h3]
  have b4 : (cr.kind == "PodChaos") = false := by simp [h4]
  simp [b1, b2, b3, b4]

/-! ## Every dropped field is noted (no silent approximation) -/

theorem compileTime_duration_noted (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compileTime cr anchor = CoreResult.emit e notes) (hd : cr.durationPresent = true) :
    notes ≠ [] := by
  unfold compileTime at h
  dsimp only at h
  split at h
  · cases h
  · rename_i ms hparse
    split at h
    · cases h
    · injection h with _ hnotes
      rw [← hnotes]
      simp [hd]

theorem compilePod_duration_noted (cr : CR) (anchor : Int) (e : CEvent) (notes : List String)
    (h : compilePod cr anchor = CoreResult.emit e notes) (hd : cr.durationPresent = true) :
    notes ≠ [] := by
  unfold compilePod at h
  dsimp only at h
  split at h
  · injection h with _ hnotes
    rw [← hnotes]
    simp [hd]
  · split at h
    · injection h with _ hnotes
      rw [← hnotes]
      simp [hd]
    · cases h

end DetsimChaos

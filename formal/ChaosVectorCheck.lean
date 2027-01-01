import ChaosMesh

/-!
# Vector refinement: the Lean Chaos Mesh model ↔ the real `wb seed from-chaosmesh`

`formal/gen_chaosmesh_vectors.py` writes a case record (the parsed CR) for each
generated CR, runs the real FTLC-built `wb seed from-chaosmesh` on the YAML, and
records its outcome (`ok` + canonical seed hash, or `refused` + exact reason).
This module parses those records and checks the Lean `compile` model against
them. `ChaosVectors.lean` embeds the recorded table and proves
`checkVectors chaosVectorsData = true` by `native_decide`, so the real C++
decision path is refined by the tested vectors; `gen_chaosmesh_vectors.py --check`
re-generates the table from `wb` in CI and fails if the C++ path drifted.
-/

namespace DetsimChaos
open DetsimChaos

def pctDecodeGo : List Char → List Char → Option String
  | [], acc => some (String.ofList acc.reverse)
  | '%' :: a :: b :: rest, acc =>
    match hexVal a, hexVal b with
    | some x, some y => pctDecodeGo rest (Char.ofNat (x * 16 + y) :: acc)
    | _, _ => none
  | c :: rest, acc => pctDecodeGo rest (c :: acc)

def pctDecode (s : String) : String := (pctDecodeGo s.toList []).getD ""

def tailStr (s : String) : String :=
  String.ofList (match s.toList with | _ :: r => r | [] => [])

def decOpt (s : String) : Option String :=
  if s == "-" then none
  else if s.startsWith "=" then some (pctDecode (tailStr s))
  else none

def decStr (s : String) : String := pctDecode s

def decList (s : String) : List String :=
  if s.isEmpty then [] else (decStr s).splitOn ","

def isOne (s : String) : Bool := s == "1"

def parseVecLine (line : String) : Option (CR × String × String) :=
  match line.splitOn "\t" with
  | [_, kind, atF, untilF, seedF, spec, mode, ioAct, ioErr, ioMP, ioML, ioMs, ioPct, ioPath,
     netAct, netLP, netL, netLC, netDP, netLat, netJit, netReo, netDir, netTgt,
     tOff, tCIP, tCI, pAct, pG, durP, expK, expV] =>
    some (
      { kind := decStr kind,
        atAnn := decOpt atF,
        untilAnn := decOpt untilF,
        seedAnn := decOpt seedF,
        specPresent := isOne spec,
        mode := decOpt mode,
        ioAction := decStr ioAct,
        ioErrno := decOpt ioErr,
        ioMethodsPresent := isOne ioMP,
        ioMethodsIsList := isOne ioML,
        ioMethods := decList ioMs,
        ioPercent := decOpt ioPct,
        ioPath := decOpt ioPath,
        netAction := decStr netAct,
        netLossPresent := isOne netLP,
        netLoss := decOpt netL,
        netLossCorrelation := decOpt netLC,
        netDelayPresent := isOne netDP,
        netLatency := decOpt netLat,
        netJitter := decOpt netJit,
        netReorder := decOpt netReo,
        netDirection := decStr netDir,
        netTargetPresent := isOne netTgt,
        timeOffset := decStr tOff,
        timeClockIdsPresent := isOne tCIP,
        timeClockIds := decList tCI,
        podAction := decStr pAct,
        podGracePeriod := decOpt pG,
        durationPresent := isOne durP },
      decStr expK,
      decStr expV)
  | _ => none

def checkVecLine (line : String) : Bool :=
  match parseVecLine line with
  | none => false
  | some (cr, ek, ev) =>
    match compile cr with
    | .compiled seed ev0 _ => ek == "ok" && hex16 (canonHash seed ev0) == ev
    | .refused r => ek == "refused" && Refusal.reason r == ev

def vectorLines (data : String) : List String :=
  (data.splitOn "\n").filter (fun l => !l.isEmpty)

def checkVectors (data : String) : Bool :=
  let ls := vectorLines data
  !ls.isEmpty && ls.foldl (fun b l => b && checkVecLine l) true

def vectorFailures (data : String) : List String :=
  (vectorLines data).filter (fun l => !checkVecLine l)

def modelResult (cr : CR) : String :=
  match compile cr with
  | .compiled seed ev0 _ => "ok:" ++ hex16 (canonHash seed ev0)
  | .refused r => "refused:" ++ Refusal.reason r

def explainFailures (data : String) : List String :=
  (vectorLines data).filterMap (fun l =>
    if checkVecLine l then none
    else match parseVecLine l with
      | none => some ("PARSE-FAIL " ++ l)
      | some (cr, ek, ev) =>
        some ((l.splitOn "	").getD 0 "?" ++ " expect=" ++ ek ++ ":" ++ ev ++
          " model=" ++ modelResult cr))

end DetsimChaos

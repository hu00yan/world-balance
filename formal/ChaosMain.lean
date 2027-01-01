import ChaosVectorCheck

open DetsimChaos

def main (args : List String) : IO UInt32 := do
  match args with
  | [path] =>
    let data ← IO.FS.readFile path
    let total := (vectorLines data).length
    let fails := explainFailures data
    IO.println s!"chaos vectors: {total - fails.length}/{total} match the Lean model"
    for l in fails do
      IO.println s!"FAIL {l}"
    pure (if fails.isEmpty then 0 else 1)
  | _ =>
    IO.println "usage: chaos-verify FILE"
    pure 2

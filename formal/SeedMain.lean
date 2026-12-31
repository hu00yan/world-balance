import Seed

/-! seedhash — the Lean model of the detsim-seed v1 parser/canonicaliser/hash,
   used by `formal/diff_seed_hash.py` to cross-check `seed/detsim_seed.py` (Python)
   on the seed corpus. It implements exactly what `Seed.lean` proves about the
   Python twin: parse → canonical keys → canonical text → FNV-1a 64. -/


open DetsimSeed

def hexDigit (n : Nat) : Char :=
  if n < 10 then Char.ofNat ('0'.toNat + n) else Char.ofNat ('a'.toNat + n - 10)

def toHex16 (x : UInt64) : String :=
  let rec go (n : Nat) (acc : List Char) : List Char :=
    if n = 0 then acc else go (n / 16) (hexDigit (n % 16) :: acc)
  let s := String.ofList (go x.toNat [])
  String.ofList (List.replicate (16 - s.length) '0' ++ s.toList)

def readSeed (path : String) : IO (Nat × List Event) := do
  let text ← IO.FS.readFile path
  pure (parseLines (text.splitOn "\n"))

def main (args : List String) : IO UInt32 := do
  match args with
  | ["hash", path] =>
    let (seed, evs) ← readSeed path
    IO.println (toHex16 (seedHash seed (pyCanon evs)))
    pure 0
  | ["show", path] =>
    let (seed, evs) ← readSeed path
    IO.print (canonText seed (pyCanon evs))
    pure 0
  | _ =>
    IO.eprintln "usage: seedhash hash|show FILE"
    pure 2

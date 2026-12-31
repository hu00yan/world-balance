import Clock
import Rand
import Sched

/-! contractsim — the virtual-component simulator for the differential test.

Emits the same JSON schema as `formal/diff/probe.c`, but every value comes
from the formal models in `Clock.lean` / `Rand.lean` / `Sched.lean` (the
virtual clock, the per-task SplitMix64 stream, the FIFO scheduler). The call
sequence mirrors `probe.c`:
  * 6 x (CLOCK_MONOTONIC, CLOCK_REALTIME) reads;
  * 3 x time();
  * getrandom of lengths 1, 7, 8, 15, 16, 33 (same task, stream continues);
  * 4 tasks enqueued [1,2,3,4], dispatched FIFO.
Usage: contractsim [seed] -/

open DetsimClock DetsimRand DetsimSched

def hexChar (n : Nat) : Char :=
  if n < 10 then Char.ofNat ('0'.toNat + n) else Char.ofNat ('a'.toNat + n - 10)

def hexByte (b : UInt8) : String :=
  let n := b.toNat
  String.ofList [hexChar (n / 16), hexChar (n % 16)]

def hexBytes (bs : List UInt8) : String :=
  bs.foldl (fun acc b => acc ++ hexByte b) ""

def rngLens : List Nat := [1, 7, 8, 15, 16, 33]

def buildJson (seed : Nat) : String := Id.run do
  let mut clockEntries : List String := []
  let mut k := 0
  for _ in List.range 6 do
    let tm := vclock seed k
    k := k + 1
    clockEntries := clockEntries ++
      ["{\"id\":\"monotonic\",\"sec\":" ++ toString tm.sec ++ ",\"nsec\":" ++ toString tm.nsec ++ "}"]
    let tr := vclock seed k
    k := k + 1
    clockEntries := clockEntries ++
      ["{\"id\":\"realtime\",\"sec\":" ++ toString tr.sec ++ ",\"nsec\":" ++ toString tr.nsec ++ "}"]
  let times := (List.range 3).map (fun i => toString (vtime seed i))
  let mut ctr := 0
  let mut rngEntries : List String := []
  for len in rngLens do
    let r := fill (UInt64.ofNat seed) ctr len
    ctr := r.2
    rngEntries := rngEntries ++
      ["{\"len\":" ++ toString len ++ ",\"got\":" ++ toString r.1.length ++
       ",\"hex\":\"" ++ hexBytes r.1 ++ "\"}"]
  let ran := runFIFO seed [1, 2, 3, 4]
  let ranJson := ",".intercalate (ran.map toString)
  let body :=
    "{\n\"arm\":\"virtual\",\n\"seed\":" ++ toString seed ++ ",\n" ++
    "\"clock\":[" ++ ",".intercalate clockEntries ++ "],\n" ++
    "\"time\":[" ++ ",".intercalate times ++ "],\n" ++
    "\"rng\":[" ++ ",".intercalate rngEntries ++ "],\n" ++
    "\"sched\":{\"enqueue\":[1,2,3,4],\"ran\":[" ++ ranJson ++ "]}\n}\n"
  pure body

def main (args : List String) : IO UInt32 := do
  let seed := match args with
    | [s] => (s.toNat?).getD 1
    | _ => 1
  IO.print (buildJson seed)
  pure 0

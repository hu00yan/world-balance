import Seed

/-!
# Seed core: bridge from `seed/seed_core.h` to the seed model in `Seed.lean`

`seed_core_canon_line`, `seed_core_sort` and `seed_core_hash` are the pure C
functions shared by `wb` and the C twin.  The code-level link is the CBMC proof
in `formal/cbmc/seed_core_refinement.cpp`; this file names the Lean bridge
(the definitions below match `Seed.lean`'s canonicaliser and hash).
-/

namespace DetsimSeed

/-- Mirror of `seed_core_canon_line` (v1.1 canonical line). -/
def coreCanonLine (e : Event) : String := e.canonLine

theorem coreCanonLine_refines (e : Event) : coreCanonLine e = Event.canonLine e := rfl

/-- Mirror of `seed_core_sort`: insertion sort of `(at, line)` keys. -/
def coreSort (evs : List Event) : List Key := cSort (evs.map Event.key)

theorem coreSort_refines (evs : List Event) : coreSort evs = pyCanon evs :=
  cCanon_eq_pyCanon evs

/-- Mirror of `seed_core_hash`: FNV-1a of the chunked canonical text. -/
def coreHash (seed : Nat) (keys : List Key) : UInt64 := seedHashC seed keys

theorem coreHash_refines (seed : Nat) (keys : List Key) :
    coreHash seed keys = seedHash seed keys :=
  seedHashC_eq seed keys

end DetsimSeed

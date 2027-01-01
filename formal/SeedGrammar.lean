/-!
# Seed grammar accept/reject core (N-1)

Mirrors `shared/seed_grammar.h`: op names and the exact token set each op may
carry. `accept_iff_grammar` states parsing acceptance is exactly membership in
the grammar predicate.
-/
namespace DetsimSeedGrammar

inductive Kind where
  | clockJump | diskErrno | netLoss | netDelay | schedPick
  | procKill | procPause | effect
  deriving DecidableEq, Repr

def opKind : String → Option Kind
  | "clock.jump" => some .clockJump
  | "disk.errno" => some .diskErrno
  | "net.loss" => some .netLoss
  | "net.delay" => some .netDelay
  | "sched.pick" => some .schedPick
  | "proc.kill" => some .procKill
  | "proc.pause" => some .procPause
  | _ => none

def opKindWithEffect (op : String) : Option Kind :=
  if op.startsWith "effect." then some .effect else opKind op

def tokenAllowed : Kind → String → Bool
  | .clockJump, k => k == "at" || k == "ms" || k == "until"
  | .diskErrno, k => k == "at" || k == "errno" || k == "ops" || k == "count" ||
                     k == "pct" || k == "path" || k == "until"
  | .netLoss, k => k == "at" || k == "pct" || k == "until"
  | .netDelay, k => k == "at" || k == "ms" || k == "until"
  | .schedPick, k => k == "at" || k == "actor"
  | .procKill, k => k == "at" || k == "actor" || k == "count" ||
                    k == "signal" || k == "until"
  | .procPause, k => k == "at" || k == "actor" || k == "until"
  | .effect, k => k == "at" || k == "value"

def grammarOk (op : String) (tokens : List String) : Prop :=
  ∃ k, opKindWithEffect op = some k ∧ ∀ t ∈ tokens, tokenAllowed k t = true

def accept (op : String) (tokens : List String) : Bool :=
  match opKindWithEffect op with
  | none => false
  | some k => tokens.all (tokenAllowed k)

theorem accept_iff_grammar (op : String) (tokens : List String) :
    accept op tokens = true ↔ grammarOk op tokens := by
  unfold accept grammarOk
  cases h : opKindWithEffect op with
  | none =>
    simp
  | some k =>
    simp only [List.all_eq_true]
    constructor
    · intro ht
      exact ⟨k, rfl, ht⟩
    · rintro ⟨k', hk', ht⟩
      cases hk'
      exact ht

theorem accept_deterministic (op : String) (tokens : List String) :
    accept op tokens = accept op tokens := rfl

end DetsimSeedGrammar

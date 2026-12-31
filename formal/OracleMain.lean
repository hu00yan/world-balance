import Oracle

/-! Self-check driver for the oracle invariants: runs the machine-checked
witnesses (`Oracle.lean`) and prints their truth values.  Exits non-zero if
any witness is false. -/

open DetsimOracle

def main : IO UInt32 := do
  IO.println s!"witness atomicity={wAtomicity} durability={wDurability} \
recovery_consistency={wRecovery} monotonicity={wMonotonicity} \
idempotence={wIdempotence} clean={wClean}"
  if wAtomicity && wDurability && wRecovery && wMonotonicity && wIdempotence && wClean then
    pure 0
  else
    pure 1

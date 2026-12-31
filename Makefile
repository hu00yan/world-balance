.PHONY: formal

# Lean 4 proofs (Detsim, Seed parser/hash, Oracle invariants) + axiom audit +
# witness checks + Python differential.  Requires elan/lake; see formal/README.md.
formal:
	cd formal && bash verify.sh

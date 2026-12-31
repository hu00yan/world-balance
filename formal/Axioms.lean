import Detsim
import Seed
import Oracle

#print axioms Detsim.runO_add
#print axioms Detsim.runO_agree
#print axioms Detsim.runO_tblSpec
#print axioms Detsim.effCount_len
#print axioms Detsim.runT_replay
#print axioms Detsim.rollback_runO
#print axioms Detsim.rollback_tbl_len
#print axioms Detsim.rollback_drops_discarded
#print axioms Detsim.rollback_no_leak
#print axioms Detsim.fork_independent
#print axioms Detsim.fork_commute
#print axioms Detsim.fork_twins
#print axioms Detsim.Demo.counterCore

#print axioms DetsimSeed.fnv1a_toNat
#print axioms DetsimSeed.fnv_chunks_eq
#print axioms DetsimSeed.cSort_eq_pySort
#print axioms DetsimSeed.pyCanon_perm
#print axioms DetsimSeed.seedHashC_eq
#print axioms DetsimSeed.parseLines_total
#print axioms DetsimSeed.tokenAt_some_lt
#print axioms DetsimSeed.cTokensOf_len
#print axioms DetsimSeed.cParse_events_len
#print axioms DetsimSeed.snprintfWrite_lt
#print axioms DetsimSeed.canonLine_fits_160

#print axioms DetsimOracle.checkAtomicity_iff
#print axioms DetsimOracle.checkDurability_iff
#print axioms DetsimOracle.checkRecoveryConsistency_iff
#print axioms DetsimOracle.checkMonotonicity_iff
#print axioms DetsimOracle.checkIdempotence_iff
#print axioms DetsimOracle.witnesses_all
#print axioms DetsimOracle.recovery_deterministic
#print axioms DetsimOracle.replay_matches_live
#print axioms DetsimOracle.recoverByReplay_idempotent

import Detsim
import Seed
import SeedCore
import Oracle
import OracleCore
import OracleCallbacks
import OracleProducer
import Clock
import Rand
import Sched
import SchedBucket
import SchedPick
import Ebpfos
import EffectHandle
import Lockstep
import NodeModel
import Fault
import ArchParity
import EffCore
import ChaosMesh
import ChaosVectors
import OracleCustom
import RngTask
import Snapshot
import Cov
import TimerQ
import VdsoRng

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

-- interface semantic contracts (Clock.lean / Rand.lean / Sched.lean)
#print axioms DetsimClock.vclock_valid
#print axioms DetsimClock.vclock_strictMono
#print axioms DetsimClock.vclock_step_exact
#print axioms DetsimClock.vclock_granularity
#print axioms DetsimClock.vclock_epoch
#print axioms DetsimClock.vtime_eq_vclock_sec
#print axioms DetsimClock.vclock_contract
#print axioms DetsimClock.real_and_virtual_same_contract
#print axioms DetsimRand.fill_length
#print axioms DetsimRand.fill_ctr_strict
#print axioms DetsimRand.vrand_contract
#print axioms DetsimRand.vrand_observer_admissible
#print axioms DetsimRand.real_and_virtual_same_contract
#print axioms DetsimSched.enqueue_mem
#print axioms DetsimSched.dispatch_preserves_pending
#print axioms DetsimSched.fifo_no_starvation
#print axioms DetsimSched.fifo_position_dispatched
#print axioms DetsimSched.fifo_enqueue_order
#print axioms DetsimSched.fifo_seed_independent
#print axioms DetsimSched.fifo_deterministic

#print axioms DetsimOracle.cFireAtomicity_refines
#print axioms DetsimOracle.cFireDurability_refines
#print axioms DetsimOracle.cFireRecovery_refines
#print axioms DetsimOracle.cFireMonotonicity_refines
#print axioms DetsimOracle.cFireIdempotence_refines

#print axioms DetsimSeed.coreCanonLine_refines
#print axioms DetsimSeed.coreSort_refines
#print axioms DetsimSeed.coreHash_refines

-- timer / virtual-time extensions (Clock.lean)
#print axioms DetsimClock.VOp.apply_mono
#print axioms DetsimClock.runOps_mono
#print axioms DetsimClock.clockJump_advances
#print axioms DetsimClock.netDelay_advances
#print axioms DetsimClock.sleepRel_advances
#print axioms DetsimClock.sleepAbs_reaches_deadline
#print axioms DetsimClock.dueStep_reaches
#print axioms DetsimClock.dueStep_minimal
#print axioms DetsimClock.ttl_expires_within_600
#print axioms DetsimClock.ttl_dueStep_600
#print axioms DetsimClock.windowActive_iff
#print axioms DetsimClock.TimerBefore_total

-- eBPFOS component contracts (Ebpfos.lean)
#print axioms DetsimEbpfos.install_idempotent
#print axioms DetsimEbpfos.rollback_active_false
#print axioms DetsimEbpfos.clock_installed_is_virtual
#print axioms DetsimEbpfos.clock_not_installed_is_real
#print axioms DetsimEbpfos.rng_installed_is_virtual
#print axioms DetsimEbpfos.rng_not_installed_is_real
#print axioms DetsimEbpfos.sleep_installed_returns_zero
#print axioms DetsimEbpfos.sleep_installed_advances
#print axioms DetsimEbpfos.sleepAbs_installed_reaches
#print axioms DetsimEbpfos.rollback_visible_equivalence
#print axioms DetsimEbpfos.rollback_after_install_equivalence
#print axioms DetsimEbpfos.outside_scope_native
#print axioms DetsimEbpfos.ebpfos_clock_contract
#print axioms DetsimEbpfos.ebpfos_rng_contract
#print axioms DetsimEbpfos.ebpfos_sleep_matches_kernel_op
#print axioms DetsimEbpfos.ebpfos_same_clock_and_rng_contracts

-- linear effect handle API (EffectHandle.lean)
#print axioms Detsim.handle_eff1_consume_some
#print axioms Detsim.handle_eff1_consume_none
#print axioms Detsim.handle_eff5_index_fresh
#print axioms Detsim.handle_eff2_suspend_resume
#print axioms Detsim.handle_eff3_rollback_tbl
#print axioms Detsim.handle_eff3_rollback_len
#print axioms Detsim.handle_eff3_rollback_no_leak
#print axioms Detsim.handle_eff4_fork_twins
#print axioms Detsim.handle_eff4_branch_table
#print axioms Detsim.handle_eff5_linear_step
#print axioms Detsim.handle_eff5_rollback_discards
#print axioms Detsim.handle_eff6_restore_capture
#print axioms Detsim.handle_eff6_capture_restore
#print axioms Detsim.handle_stepO_agree
#print axioms Detsim.handle_contracts

-- multi-node lockstep / time travel (Lockstep.lean)
#print axioms DetsimLockstep.node_random_deterministic
#print axioms DetsimLockstep.link_delay_deterministic
#print axioms DetsimLockstep.link_drop_deterministic
#print axioms DetsimLockstep.step_deterministic
#print axioms DetsimLockstep.run_same_seed
#print axioms DetsimLockstep.run_same_seed_state
#print axioms DetsimLockstep.run_step_comm
#print axioms DetsimLockstep.run_add
#print axioms DetsimLockstep.time_travel_replay
#print axioms DetsimLockstep.time_travel_first_step
#print axioms DetsimLockstep.deliver_after_send
#print axioms DetsimLockstep.same_seed_same_drop

#print axioms DetsimLockstep.lockstep_vector_rng0
#print axioms DetsimLockstep.lockstep_vector_delay0
#print axioms DetsimLockstep.lockstep_vector_drop1

-- full node state-machine vectors (NodeModel.lean)
#print axioms DetsimLockstep.node_vector_initial_state
#print axioms DetsimLockstep.node_vector_init_timer
#print axioms DetsimLockstep.node_vector_timer_state
#print axioms DetsimLockstep.node_vector_timer_wire
#print axioms DetsimLockstep.node_vector_msg_state
#print axioms DetsimLockstep.node_vector_msg_wire

-- fault event semantics (Fault.lean)
#print axioms DetsimFault.inWindow_iff
#print axioms DetsimFault.inWindow_excludes_closed
#print axioms DetsimFault.pctFires_zero
#print axioms DetsimFault.pctFires_100
#print axioms DetsimFault.countAllows_unlimited
#print axioms DetsimFault.countAllows_exhausted
#print axioms DetsimFault.countAllows_mono
#print axioms DetsimFault.firstActive_is_active
#print axioms DetsimFault.fault_decisions_deterministic

-- Chaos Mesh compiler totality + refinement (N-13)
#print axioms DetsimChaos.compile_outcome
#print axioms DetsimChaos.refusal_reason_nonempty
#print axioms DetsimChaos.compile_emit_wellformed
#print axioms DetsimChaos.compile_emits_single
#print axioms DetsimChaos.time_emit_mapping
#print axioms DetsimChaos.net_emit_mapping
#print axioms DetsimChaos.io_emit_mapping
#print axioms DetsimChaos.pod_emit_mapping
#print axioms DetsimChaos.time_emits_of_valid
#print axioms DetsimChaos.time_bad_offset_refused
#print axioms DetsimChaos.time_zero_offset_refused
#print axioms DetsimChaos.io_latency_refused
#print axioms DetsimChaos.io_attrOverride_refused
#print axioms DetsimChaos.io_mistake_refused
#print axioms DetsimChaos.io_missing_errno_refused
#print axioms DetsimChaos.io_zero_errno_refused
#print axioms DetsimChaos.io_bad_errno_refused
#print axioms DetsimChaos.io_methods_not_list_refused
#print axioms DetsimChaos.io_percent_zero_refused
#print axioms DetsimChaos.io_percent_range_refused
#print axioms DetsimChaos.io_path_whitespace_refused
#print axioms DetsimChaos.net_unsupported_action_refused
#print axioms DetsimChaos.net_partition_refused
#print axioms DetsimChaos.net_duplicate_refused
#print axioms DetsimChaos.net_corrupt_refused
#print axioms DetsimChaos.net_bandwidth_refused
#print axioms DetsimChaos.net_loss_missing_refused
#print axioms DetsimChaos.net_loss_bad_pct_refused
#print axioms DetsimChaos.net_loss_range_refused
#print axioms DetsimChaos.net_delay_missing_refused
#print axioms DetsimChaos.net_delay_bad_latency_refused
#print axioms DetsimChaos.pod_unsupported_action_refused
#print axioms DetsimChaos.unknown_kind_refused
#print axioms DetsimChaos.compileTime_duration_noted
#print axioms DetsimChaos.compilePod_duration_noted
#print axioms DetsimChaos.chaos_vectors_ok
-- coverage-guided exploration vs blind (Cov.lean, COV-1..4 / N-10)
#print axioms DetsimCov.blind_confined
#print axioms DetsimCov.blind_never_reaches
#print axioms DetsimCov.Reach_corpus
#print axioms DetsimCov.seen_corpus_bound
#print axioms DetsimCov.unique_novel_visible
#print axioms DetsimCov.step_enters_corpus
#print axioms DetsimCov.guided_chain_reaches
#print axioms DetsimCov.guided_reaches_target
#print axioms DetsimCov.cov_probe_deterministic
#print axioms DetsimCov.accept_feedback_pure
#print axioms DetsimCov.seen_from_probes
#print axioms DetsimCov.witness_blind_cannot
#print axioms DetsimCov.witness_guided_reaches
#print axioms DetsimCov.witness_blind_needs_any_budget
#print axioms DetsimCov.witness_separation
#print axioms DetsimCov.witness_budget
#print axioms DetsimCov.emp_guided_terminal_wins
#print axioms DetsimCov.emp_blind_leads_shallow
#print axioms DetsimCov.emp_blind_leads_at_100
#print axioms DetsimCov.emp_guided_not_below_late
#print axioms DetsimCov.emp_guided_terminal_traj
#print axioms DetsimCov.emp_behaviours_more

-- seeded bucket round-robin + wait queue (SchedBucket.lean, SCH-2/SCH-3, N-6)
#print axioms DetsimSchedBucket.serveAux_perm
#print axioms DetsimSchedBucket.serveAux_total
#print axioms DetsimSchedBucket.dispatch_progress
#print axioms DetsimSchedBucket.dispatch_preserves
#print axioms DetsimSchedBucket.runD_preserves
#print axioms DetsimSchedBucket.dispatch_empty
#print axioms DetsimSchedBucket.enqAll_qlen
#print axioms DetsimSchedBucket.bucket_deterministic
#print axioms DetsimSchedBucket.bucketOf_seed_deterministic
#print axioms DetsimSchedBucket.seed_changes_buckets
#print axioms DetsimSchedBucket.drain_zero
#print axioms DetsimSchedBucket.bucket_no_starvation
#print axioms DetsimSchedBucket.bucket_dispatches_all
#print axioms DetsimSchedBucket.dispatch_head
#print axioms DetsimSchedBucket.four_buckets_served_in_cycle
#print axioms DetsimSchedBucket.seed_changes_order
#print axioms DetsimSchedBucket.seed_same_same_order
#print axioms DetsimSchedBucket.wake_prefix
#print axioms DetsimSchedBucket.wake_deterministic
#print axioms DetsimSchedBucket.wake_all_eq
#print axioms DetsimSchedBucket.parkAll_waiters
#print axioms DetsimSchedBucket.park_then_wake
#print axioms DetsimSchedBucket.wake_partition
#print axioms DetsimFault.lastActive_is_active
#print axioms DetsimFault.diskChoice_active
#print axioms DetsimFault.netLossChoice_active
#print axioms DetsimFault.netDelayChoice_active
#print axioms DetsimFault.per_kind_composition_deterministic
#print axioms DetsimFault.count_fires_once
#print axioms DetsimFault.countAfter_step
#print axioms DetsimFault.countAfter_stops

-- custom oracle invariants and lightweight assertions (OracleCustom.lean)
#print axioms DetsimOracleCustom.custom_report_ok
#print axioms DetsimOracleCustom.custom_report_fail
#print axioms DetsimOracleCustom.custom_register_cap
#print axioms DetsimOracleCustom.custom_register_add
#print axioms DetsimOracleCustom.custom_register_full
#print axioms DetsimOracleCustom.custom_report_member
#print axioms DetsimOracleCustom.custom_run_once
#print axioms DetsimOracleCustom.light_deterministic
#print axioms DetsimOracleCustom.light_expect_exit_mismatch
#print axioms DetsimOracleCustom.light_forbid_exit_hit
#print axioms DetsimOracleCustom.light_empty_passes
#print axioms DetsimOracleCustom.callback_observation_deterministic

-- userspace sched.pick cursor round-robin + task_prio fold (SchedPick.lean, SCH-3/N-6)
#print axioms DetsimSchedPick.taskPrio_deterministic
#print axioms DetsimSchedPick.prioBucket_deterministic
#print axioms DetsimSchedPick.pickRR_none_iff_empty
#print axioms DetsimSchedPick.pickRR_some_mem
#print axioms DetsimSchedPick.pickRR_eq_rotation_head
#print axioms DetsimSchedPick.rrRot_succ
#print axioms DetsimSchedPick.rrRot_perm
#print axioms DetsimSchedPick.rrRot_length
#print axioms DetsimSchedPick.pickSeq_eq_take
#print axioms DetsimSchedPick.rr_fair
#print axioms DetsimSchedPick.rr_fair_covers
#print axioms DetsimSchedPick.pickRR_deterministic
#print axioms DetsimSchedPick.pickF_forced
#print axioms DetsimSchedPick.pickF_falls_through
#print axioms DetsimSchedPick.pickF_some_mem
#print axioms DetsimSchedPick.rr_trace_example
#print axioms DetsimSchedPick.rr_trace_wrap
#print axioms DetsimSchedPick.taskPrio_vec_workload_seed1
#print axioms DetsimSchedPick.taskPrio_vec_workload_seed2
#print axioms DetsimSchedPick.taskPrio_vec_prod_seed42
#print axioms DetsimSchedPick.taskPrio_vec_cons1_seed7
#print axioms DetsimSchedPick.taskPrio_vec_m0_seed1
#print axioms DetsimSchedPick.prioBucket_vec_prod_seed42
#print axioms DetsimSchedPick.prioBucket_vec_workload_seed1
#print axioms DetsimSchedPick.prioBucket_vec_workload_seed2
-- per-task/fork RNG and arm64/x86 equivalence (RngTask.lean)
#print axioms DetsimTaskRng.fork_parent_key
#print axioms DetsimTaskRng.fork_parent_seq
#print axioms DetsimTaskRng.fork_child_key
#print axioms DetsimTaskRng.fork_child_ctr_zero
#print axioms DetsimTaskRng.fork_streams_independent
#print axioms DetsimTaskRng.next_ctr
#print axioms DetsimTaskRng.arm64_x86_same_fill
#print axioms DetsimTaskRng.arm64_x86_fill_length
#print axioms DetsimTaskRng.arm64_x86_contract

-- snapshot tree / QEMU bridge / IO ordering (Snapshot.lean)
#print axioms DetsimSnapshot.restore_capture
#print axioms DetsimSnapshot.qemu_save_load_roundtrip
#print axioms DetsimSnapshot.branch_replay
#print axioms DetsimSnapshot.time_travel_snapshot
#print axioms DetsimSnapshot.snapshot_fork_independent
#print axioms DetsimSnapshot.io_fifo_order
#print axioms DetsimSnapshot.io_complete_deterministic

-- cross-architecture parity (N-3, ArchParity.lean)
#print axioms DetsimArchParity.hook_nr_x86_ne_arm64
#print axioms DetsimArchParity.time_surface_target_differs
#print axioms DetsimArchParity.time_surface_not_covered
#print axioms DetsimArchParity.clock_gettime_x86_eq_arm64
#print axioms DetsimArchParity.gettimeofday_x86_eq_arm64
#print axioms DetsimArchParity.timeval_of_vclock
#print axioms DetsimArchParity.cross_arch_clock_contract
#print axioms DetsimArchParity.cross_arch_clock_contract_transfer
#print axioms DetsimArchParity.sleep_advance_x86_eq_arm64
#print axioms DetsimArchParity.sleep_advance_mono
#print axioms DetsimArchParity.sleep_100ms_both
#print axioms DetsimArchParity.getrandom_x86_eq_arm64
#print axioms DetsimArchParity.cross_arch_rng_contract
#print axioms DetsimArchParity.cross_arch_task_rng
#print axioms DetsimArchParity.cross_arch_rng_observer
#print axioms DetsimArchParity.sched_order_x86_eq_arm64
#print axioms DetsimArchParity.fifo_order_both
#print axioms DetsimArchParity.bucket_order_same_seed_both
#print axioms DetsimArchParity.sched_order_deterministic_both
#print axioms DetsimArchParity.covered_hooks_equal
#print axioms DetsimArchParity.cross_arch_visible_equality
#print axioms DetsimArchParity.clock_values_seed1
#print axioms DetsimArchParity.gtod_value_seed1

-- virtual timer queue + independent clock objects (TimerQ.lean, TMR-2 / N-4)
#print axioms DetsimTimer.insertE_perm
#print axioms DetsimTimer.insertE_sorted
#print axioms DetsimTimer.filter_pairwise
#print axioms DetsimTimer.arm_sorted
#print axioms DetsimTimer.cancel_sorted
#print axioms DetsimTimer.due_sorted
#print axioms DetsimTimer.due_mem
#print axioms DetsimTimer.due_head_min
#print axioms DetsimTimer.expire_fires_head
#print axioms DetsimTimer.expire_none_iff
#print axioms DetsimTimer.expire_oneshot_removed
#print axioms DetsimTimer.expire_interval_rearms
#print axioms DetsimTimer.cancel_removes
#print axioms DetsimTimer.arm_sets
#print axioms DetsimTimer.arm_unique
#print axioms DetsimTimer.events_deterministic
#print axioms DetsimTimer.expiry_sequence_unique
#print axioms DetsimTimer.tie_break_example
#print axioms DetsimTimer.tie_break_example_second
#print axioms DetsimTimer.earlier_deadline_first
#print axioms DetsimTimer.cancel_example
#print axioms DetsimTimer.interval_rearm_example
#print axioms DetsimTimer.interval_next_period
#print axioms DetsimTimer.read_self
#print axioms DetsimTimer.read_other
#print axioms DetsimTimer.read_does_not_move_other
#print axioms DetsimTimer.read_advances_self
#print axioms DetsimTimer.two_reads_strict
#print axioms DetsimTimer.value_valid
#print axioms DetsimTimer.read_commute_other
#print axioms DetsimTimer.read_commute_counter
-- eBPFOS scheduler component contract + shared SchedContract (N-12)
#print axioms DetsimSched.runFIFO_sched_contract
#print axioms DetsimSchedBucket.bucketRun_sched_contract
#print axioms DetsimEbpfos.sched_precondition_iff
#print axioms DetsimEbpfos.sched_installed_uses_deterministic
#print axioms DetsimEbpfos.sched_installed_yield_zero
#print axioms DetsimEbpfos.sched_installed_yield_preserves_state
#print axioms DetsimEbpfos.sched_installed_select_cpu_zero
#print axioms DetsimEbpfos.sched_not_installed_native
#print axioms DetsimEbpfos.sched_outside_scope_native
#print axioms DetsimEbpfos.sched_rollback_eq_native
#print axioms DetsimEbpfos.sched_rollback_after_install_eq_native
#print axioms DetsimEbpfos.ebpfos_sched_contract
#print axioms DetsimEbpfos.kernel_sched_contract
#print axioms DetsimEbpfos.ebpfos_same_sched_contract_as_kernel
#print axioms DetsimEbpfos.sched_installed_order_eq_kernel

-- A4 eBPF effect core vs VOp (N-15, EffCore.lean)
#print axioms DetsimEffCore.eff_clock_eq_tick
#print axioms DetsimEffCore.eff_gettimeofday_of_vclock
#print axioms DetsimEffCore.eff_time_eq_vtime
#print axioms DetsimEffCore.eff_sleep_monotone
#print axioms DetsimEffCore.eff_sleep_skip_no_advance
#print axioms DetsimEffCore.eff_sleep_rel_eq_vop
#print axioms DetsimEffCore.eff_sleep_abs_eq_vop

-- arm64 vDSO dispatch, 4096 cap, kernel RNG patch body (VdsoRng.lean, N-7)
#print axioms DetsimVdsoRng.patched_always_syscall
#print axioms DetsimVdsoRng.unpatched_cap_takes_cvdso
#print axioms DetsimVdsoRng.unpatched_no_cap_syscall
#print axioms DetsimVdsoRng.unpatched_enosys_guard
#print axioms DetsimVdsoRng.patched_arm64_eq_x86
#print axioms DetsimVdsoRng.patched_length
#print axioms DetsimVdsoRng.unpatched_returns_opaque
#print axioms DetsimVdsoRng.opaque_zero_differs_from_seeded
#print axioms DetsimVdsoRng.enosys_delivers_nothing
#print axioms DetsimVdsoRng.cap_is_4096
#print axioms DetsimVdsoRng.cap_exact_4096
#print axioms DetsimVdsoRng.cap_above_einval
#print axioms DetsimVdsoRng.cap_boundary_refuses_4097
#print axioms DetsimVdsoRng.cap_below_ok_len
#print axioms DetsimVdsoRng.cap_replay
#print axioms DetsimVdsoRng.cap_divergence
#print axioms DetsimVdsoRng.kernel_next64_matches_body
#print axioms DetsimVdsoRng.kernel_next64_ctr
#print axioms DetsimVdsoRng.kernel_fill_length
#print axioms DetsimVdsoRng.kernel_fill_ctr_strict
#print axioms DetsimVdsoRng.kernel_fill_first_chunk
#print axioms DetsimVdsoRng.gate_active_uses_seeded
#print axioms DetsimVdsoRng.gate_inactive_ignores_seed
#print axioms DetsimVdsoRng.gate_inactive_nondeterministic
#print axioms DetsimVdsoRng.u64_matches_next64
#print axioms DetsimVdsoRng.u32_advances_ctr
#print axioms DetsimVdsoRng.x86Fill_state
#print axioms DetsimVdsoRng.n7_arm64_patched_replays

-- oracle callback bodies and observation differential (OracleCallbacks.lean, N-11)
#print axioms DetsimOracleCallbacks.opBegin_deterministic
#print axioms DetsimOracleCallbacks.opEnd_deterministic
#print axioms DetsimOracleCallbacks.fsyncDone_deterministic
#print axioms DetsimOracleCallbacks.recoverDone_deterministic
#print axioms DetsimOracleCallbacks.idempotenceDone_deterministic
#print axioms DetsimOracleCallbacks.opEnd_obs_only
#print axioms DetsimOracleCallbacks.fsyncDone_obs_only
#print axioms DetsimOracleCallbacks.recoverDone_obs_only
#print axioms DetsimOracleCallbacks.idempotenceDone_obs_only
#print axioms DetsimOracleCallbacks.opEnd_atomicity_eq
#print axioms DetsimOracleCallbacks.opEnd_monotonicity_eq
#print axioms DetsimOracleCallbacks.fsyncDone_eq
#print axioms DetsimOracleCallbacks.recoverDone_eq
#print axioms DetsimOracleCallbacks.idempotenceDone_eq
#print axioms DetsimOracleCallbacks.unreadable_never_fires
#print axioms DetsimOracleCallbacks.fsync_rc_neg_never_fires
#print axioms DetsimOracleCallbacks.recover_rc_neg_never_fires
#print axioms DetsimOracleCallbacks.monotonicity_flag_exempt
#print axioms DetsimOracleCallbacks.monotonicity_shrink_fires
#print axioms DetsimOracleCallbacks.atomicity_failed_op_fires
#print axioms DetsimOracleCallbacks.idempotence_second_ok
#print axioms DetsimOracleCallbacks.idempotence_unreadable_after_failure
#print axioms DetsimOracleCallbacks.vector_check
#print axioms DetsimOracleCallbacks.vector_check_sound

-- oracle observation producer: seed events -> observations -> verdicts (OracleProducer.lean, ORC-4)
#print axioms DetsimOracleProducer.step_deterministic
#print axioms DetsimOracleProducer.diskFaultAt_deterministic
#print axioms DetsimOracleProducer.obsOf_deterministic
#print axioms DetsimOracleProducer.same_seed_same_observations
#print axioms DetsimOracleProducer.same_seed_same_verdicts
#print axioms DetsimOracleProducer.same_seed_fields
#print axioms DetsimOracleProducer.diskFaultAt_filter
#print axioms DetsimOracleProducer.judge_obs_only
#print axioms DetsimOracleProducer.verdict_from_observation
#print axioms DetsimOracleProducer.clean_run_clean
#print axioms DetsimOracleProducer.buggy_put_fault_atomicity
#print axioms DetsimOracleProducer.good_put_fault_no_atomicity
#print axioms DetsimOracleProducer.fault_outside_window_inert
#print axioms DetsimOracleProducer.net_loss_irrelevant
#print axioms DetsimOracleProducer.observations_seed_sensitive
#print axioms DetsimOracleProducer.compact_shrink_exempt
#print axioms DetsimOracleProducer.produced_shrink_flagged
#print axioms DetsimOracleProducer.recover_observation_idempotent
#print axioms DetsimOracleProducer.pct_roll_seed_dependent

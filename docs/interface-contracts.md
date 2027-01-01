# Replaced nondeterministic APIs — semantic contracts, Lean proofs, mapping

Tenghu's requirement: every nondeterministic interface world-balance substitutes
must be described by a **semantic contract**, the substitute must be proved to
satisfy it, and the real kernel implementation is modelled as an arbitrary
oracle satisfying the same contract — so the substitute and the real API are a
refinement pair at contract level. Where proofs stop, a differential test runs
the same API call sequence against the real kernel and against the component
and compares the observable semantics.

All Lean files live in `formal/` and are built by `lake build`
(`make formal` runs everything). No `sorry`; axioms are Lean's standard
`propext`, `Quot.sound`, `Classical.choice` (`formal/Axioms.lean`).

## 1. Clocks — `formal/Clock.lean`

Contract (`ClockContract epoch gran maxStep ids val`) over a trace of
`(clock id, timespec)` reads:

| field | meaning |
|---|---|
| `valid` | `0 ≤ nsec < 10^9` for every reading |
| `mono` | readings of the same clock id never go backwards |
| `step` | consecutive reads of the same clock id advance by ≤ `maxStep` per call |
| `quant` | readings are multiples of the granularity `gran` |
| `epochFloor` | `CLOCK_REALTIME` seconds ≥ `epoch` (sane epoch) |
| `realtime_ge_monotonic` | `CLOCK_REALTIME` never reads before `CLOCK_MONOTONIC` at the same/later observation |

Condensed meaning: monotone non-decreasing; continuous within one clock id;
consistency against `CLOCK_MONOTONIC`; precision/step bounds; reasonable epoch.

**Virtual clock model** (`vclock seed n`, mirrors `kernel/a4/src/detsim_eff.c`):
`ticks = seed*10^6 + n`, `sec = 1700000000 + ticks/1000`,
`nsec = (ticks % 1000)*10^6`; counter pre-increments per call
(`map_update(mctr, 0, seed * 1000000ULL)`); `time()` hook
`vtime seed n = 1700000000 + (seed % 1000)*1000 + n` (`fmod_ret` on
`__x64_sys_time`).

Proved theorems:

| theorem | statement |
|---|---|
| `vclock_valid` | every virtual reading is a valid timespec |
| `vclock_strictMono` | `n < m → ns(vclock n) < ns(vclock m)` |
| `vclock_step_exact` | consecutive reads advance by exactly 1 ms (`1000000` ns) |
| `vclock_granularity` | every reading is a multiple of 1 ms |
| `vclock_epoch` | `sec ≥ 1700000000` (2023-11-14T22:13:20Z) |
| `vtime_eq_vclock_sec` | for `seed < 1000`, the `time()` hook equals `vclock`'s seconds at the matching index |
| `vclock_contract` | **the virtual clock satisfies `ClockContract 1700000000 1000000 1000000`** |
| `contract_monotonic` / `contract_valid` / `contract_step` | any implementation satisfying the contract yields the same client-visible guarantees |
| `virtual_refines_contract` | refinement: the virtual component is an instance of the contract |
| `real_and_virtual_same_contract` | a real implementation satisfying the contract and the virtual clock satisfy the *same* predicate instance — interchangeable at contract level |

The real kernel's `clock_gettime`/`time` is represented as an arbitrary
`realVal : Nat → TimeSpec` with `ClockContract` assumption: nothing in the
client theorems inspects the virtual formula, so every contract-level proof
transfers between the two implementations.

## 2. Randomness — `formal/Rand.lean`

Contract (`RandContract impl` for `impl : seed → length → bytes`):

| field | meaning |
|---|---|
| `length` | every call returns exactly the requested number of bytes |
| `deterministic` | same (seed, length) replayed → same bytes |

Observer-arbitrary requirement: `ObserverAdmissible len w := w.length = len` —
the contract constrains only the length; every word of that length is
admissible to an observer, so the deterministic substitute and the real CRNG
are observationally interchangeable. Repeats are allowed (no uniqueness is
promised by `getrandom(2)` either); freshness is tracked at the counter level.

**Implementation model** (`detsim_mix64`, `detsim_rng_next64`, `detsim_rng_fill`
in `kernel/a3/src/apply_rng_patch.cpp`): `next64 key ctr = mix64(key ^
(ctr * 0xD6E8FEB86659FD93))`, little-endian bytes, up to 8 bytes per
counter increment (per-task counter starts at 0 and is pre-incremented).

Proved theorems:

| theorem | statement |
|---|---|
| `chunk_length` | a chunk of `n` bytes has length `n` |
| `fill8_length` | `k` full blocks produce `8*k` bytes |
| `fill_length` | **`fill` returns exactly `len` bytes for every `len`** |
| `fill_ctr_strict` | a non-empty call strictly advances the per-task counter (fresh indices) |
| `fill8_ctr` | counter accounting `ctr + k` |
| `vrand_contract` | **the seed-derived stream satisfies `RandContract`** |
| `vrand_observer_admissible` | its output is observer-admissible (length-correct, values arbitrary) |
| `real_and_virtual_same_contract` | real `getrandom` (modelled as any `RandContract`) and the virtual stream satisfy the same contract |

## 3. Scheduler — `formal/Sched.lean`

Contract (FIFO model of `kernel/a2/src/detsched.bpf.c` mode 0 /
`kernel/laneA/src/fifo.bpf.c`): single FIFO run queue, `select_cpu → 0`,
`enqueue` appends at the tail (`scx_bpf_dispatch` to the DSQ), `dispatch` pops
the head (`scx_bpf_consume`), `SCX_SLICE_*` with no timer preemption.

| property | theorem |
|---|---|
| no lost wakeup | `enqueue_mem` (an enqueued task is in the queue), `dispatch_preserves_pending` / `runDispatch_preserves_pending` (dispatch never drops a pending task except by running it) |
| every runnable task is scheduled | `fifo_no_starvation` (after `queue.length` ticks every queued task has been dispatched), `fifo_position_dispatched` (the task at index `k` runs at tick `k+1`) |
| same seed, same order | `fifo_enqueue_order` (dispatch order = enqueue order), `fifo_seed_independent` (order does not depend on the seed), `fifo_deterministic` |

**Shared scheduler contract** (`SchedContract` in `formal/Sched.lean`):
`no_loss`, `seed_deterministic`, `replay_deterministic`. Both policies satisfy
it — the kernel FIFO (`runFIFO_sched_contract`) and the seeded buckets
(`bucketRun_sched_contract`) — and so does the eBPFOS scheduler/wait component
(`DetsimEbpfos.ebpfos_sched_contract`). Its precondition is
`st.active = true` (`inScope ∧ installed`); in scope the visible order is the
same deterministic policy (`sched_installed_order_eq_kernel`), `sched_yield`
returns 0 and `select_task_rq_fair` returns CPU 0; outside scope and after
rollback the native order/return values are restored
(`sched_outside_scope_native`, `sched_rollback_eq_native`).
`ebpfos_same_sched_contract_as_kernel` proves the eBPFOS component and the
kernel route are instances of the same `SchedContract` with equal order.

## 4. Differential semantics test — `formal/diff/`

`formal/diff/probe.c` (FTLC-built) runs a fixed sequence of the real APIs:

* `clock_gettime(CLOCK_MONOTONIC)` and `clock_gettime(CLOCK_REALTIME)`
  interleaved 6× each; `time(NULL)` 3×;
* `getrandom(2)` (Linux) / `getentropy` (macOS) with lengths
  `1, 7, 8, 15, 16, 33`;
* 4 pthread workers behind a barrier — liveness/wakeup check.

`formal/ContractSim.lean` (`contractsim`) emits the **same JSON schema** from
the Lean models (virtual clock, seed-derived RNG stream, FIFO scheduler).

`formal/diff/semantic_diff.cpp` checks each arm against the contract:
valid timespecs, per-clock monotonicity, step bound, granularity (virtual),
epoch floor, realtime ≥ monotonic, exact RNG lengths, scheduler liveness (all
enqueued tasks ran, no duplicate), FIFO order and same-seed determinism, and a
different-seed difference for the virtual arm. Exit 1 on any violation.

Run: `make formal` (runs `verify.sh`, which runs the differential test). In CI
`.github/workflows/formal.yml` installs FTLC and runs the same script, so both
the real-kernel arm and the virtual arm are exercised on Linux. Locally on this
Mac the real arm runs against the host kernel and the virtual arm against the
Lean models.

## 5. Coverage / honest gaps

* The proofs are about the formal models of the substitute components, not the
  C/BPF/kernel C code itself; the mapping to source sites is by construction
  (the constants and formulas match line by line). The differential test is the
  bridge for the executable implementations.
* The contracts are deliberately loose in places where POSIX is loose: the RNG
  contract constrains only lengths (unpredictability cannot be proved of the
  deterministic substitute and is not required — the goal is API equivalence
  for a caller), and repeats are allowed; the clock contract on the real
  kernel uses a large `maxStep` (scheduling delays).
* Cross-CPU / concurrency semantics beyond the single-FIFO-queue model and
  timer/interrupt behaviour are out of scope of this file (see `kernel/laneA/DESIGN.md`).

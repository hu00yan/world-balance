> **world-balance layout.** In this repository the oracle library is C++23: `oracle/src/inv.hpp`
> + `inv.cpp`, workloads `oracle/workload/{kvd2i.cpp,logq.cpp}`, seeds `oracle/seeds/`.
> Quickest repro (after `make && ./wb doctor --build` from the repo root):
>
> ```sh
> ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile seed/examples/fault.seed
> ./wb scan --bin oracle/bin/kvd2i_m1 --ops oracle/seeds/ops.seed --n 150 --rng 7
> bash oracle/run.sh        # full mutant matrix + random fault-plan scans
> ```
>
> The commands below are the original egress-a ones (`~/detsim-F3/F3`, `~/detsim-F/harness`, where the
sources were still C); `.c` names map to the `.cpp` files here;
> paths map 1:1 to this directory layout.

# detsim F3 — reusable invariant oracle library

Status (2026-12-31, egress-a): **done**. A small FTLC-built library (`src/inv.hpp` +
`src/inv.cpp`) encapsulates five reusable state invariants; workloads attach through one
callback struct. Validated against the known kvd2 bugs plus one injected mutant per
invariant class, plus a second independent clean workload (`logq`) with zero false
positives over 100 fault plans.

## 1. Library (FTLC, header + one .c)

`src/inv.hpp`:

```c
typedef struct inv_env {
    void *ctx;
    uint32_t (*sig)(void *ctx);          /* committed in-memory state signature */
    uint32_t (*durable_sig)(void *ctx);  /* replay durable log -> state sig, or INV_UNREADABLE */
    size_t   (*size)(void *ctx);         /* monotone size (journal length) */
    int      (*recover)(void *ctx);      /* run recovery procedure; rc < 0 = failed */
} inv_env;
void inv_init(const inv_env *env);
void inv_op_begin(const char *op, int type);
void inv_op_end(int rc, unsigned flags);    /* flags: INV_F_COMPACT, INV_F_RECOVER */
void inv_fsync_done(int rc);
void inv_recover_done(int rc);
void inv_summary(void);                     /* prints INVSTAT */
```

Attaching a workload is: `#include "../src/inv.hpp"`, fill `inv_env` with four callbacks,
`inv_init()`, wrap each operation with `inv_op_begin`/`inv_op_end`, and call
`inv_fsync_done` after a successful fsync and `inv_recover_done` after a successful
recover. `inv.cpp` compiles into the workload (FTLC has no shared libraries).

Invariants checked and when they are evaluated:

| invariant | check | when |
|---|---|---|
| `atomicity` | failed op (rc<0) must not change `sig()` | every failed op |
| `durability` | `durable_sig() == sig()` | after every successful fsync |
| `recovery_consistency` | `durable_sig() == sig()` | after every successful recover |
| `monotonicity` | `size()` never shrinks | every op (exempt if rc>=0 and `INV_F_COMPACT`/`INV_F_RECOVER`) |
| `idempotence` | a second `recover()` leaves `sig()` unchanged | after every successful recover |

A violation prints `INVARIANT <kind> op=... key=value...`; exit prints
`INVSTAT checks <kind>=N ... fires <kind>=N ...` — per-invariant evaluations and violations.
A failed durable read (injected I/O fault) returns `INV_UNREADABLE` and is skipped rather
than reported; a retry-recover that fails only because the durable source became
unreadable is likewise not counted as an idempotence violation.

## 2. Workloads attached

- `workload/kvd2i.cpp` — kvd2 (journal KV store) wired to the library; `KVD_MUT=0..4`
  selects the original kvd2 or one injected bug per invariant class.
- `workload/logq.cpp` — independent 8-counter append-only store (absolute-value 5-byte
  journal) wired to the same library; expected to pass all five invariants.

## 3. Mutant matrix (single run, no fault and with `--disk-errno EIO@10,15`)

`KVD_MUT` definitions: 0 = original kvd2, 1 = durability bug (journal written only to
memory), 2 = recovery consistency bug (recover drops the last journal record),
3 = monotonicity bug (failed journal write resets `jlen`), 4 = idempotence bug (the second
recover call mutates the table). Full log: `results/mutant_matrix.txt`.

| binary | no fault — fires | EIO@10 — fires |
|---|---|---|
| kvd2i_m0 (original) | none | **atomicity ×5** (4 put, 1 del, 1 recover) |
| kvd2i_m1 | **durability ×1** | durability ×1 + atomicity ×2 (base bug) |
| kvd2i_m2 | **recovery_consistency ×1** | base atomicity ×5 |
| kvd2i_m3 | none | **monotonicity ×1** (`size=18->0`) + base atomicity ×5 |
| kvd2i_m4 | **idempotence ×1** | base atomicity ×5 |
| logq (clean) | none | none |

Both known kvd2 bugs are caught through the `atomicity` oracle:
- `do_put` updates the table before the journal write, so injected EIO leaves memory
  ahead of disk (the four put/del violations above);
- `do_recover` clears the table before its `pread` can fail (the `op=recover` violation).
The 3-plan durability hits on plain kvd2 in the random scan are the same root defect
surfacing later at the next successful fsync (memory ahead of the replayed journal).

## 4. Random fault-plan scan — how often each invariant fires

`wb scan --n 150 --rng 7`, 16-byte random fault plans (same generator shape as lane F
`scan_inv.py`), one binary per run. Per-run `INVSTAT` counts are summed.

| binary | plans | atomicity hit/fires | durability | recovery_consistency | monotonicity | idempotence |
|---|---|---|---|---|---|---|
| kvd2i_m0 (kvd2) | 150 | 40 / 137 | 3 / 3 | 0 | 0 | 0 |
| kvd2i_m1 (durability bug) | 150 | 24 / 29 | **129 / 129** | 0 | 0 | 0 |
| kvd2i_m2 (recovery bug) | 150 | 40 / 137 | 3 / 3 | **108 / 108** | 0 | 0 |
| kvd2i_m3 (monotonicity bug) | 150 | 40 / 137 | 3 / 3 | 0 | **23 / 23** | 0 |
| kvd2i_m4 (idempotence bug) | 150 | 40 / 137 | 3 / 3 | 0 | 0 | **108 / 108** |
| logq (clean) | 100 | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 | 0 / 0 |

Checks evaluated (kvd2i_m0, 150 plans): atomicity 250, durability 115,
recovery_consistency 111, monotonicity 2025, idempotence 111.
Checks evaluated (logq, 100 plans): 143 / 147 / 208 / 990 / 208 — all active, zero fires.
The four mutant binaries share the original kvd2 base bug so they also carry the base
atomicity/durability hits; each injected bug adds a large, consistent hit rate on its own
invariant.

Journal-full path: `kvd2i_m0` with `ops2.seed` (368 ops) gives
`INVSTAT checks atomicity=0 durability=2 recovery_consistency=2 monotonicity=367 idempotence=2`,
0 fires — the successful recover/compact exemptions hold.

## 5. Repro (egress-a, home `/home/boxd`)

```bash
# source lives at ~/detsim-F3/F3 (copied from this handoff dir); seeds ops.seed/ops2.seed/lq.seed
cd ~/detsim-F3/F3
bash run.sh          # FTLC builds all binaries, prints the matrix, reruns the 6 scans
# outputs: scan_m0.json .. scan_m4.json, scan_logq.json
```

Individual step:
```bash
~/ftlc -O2 -DKVD_MUT=0 -o kvd2i_m0 workload/kvd2i.cpp src/inv.c
~/ftlc -O2 -o logq workload/logq.cpp src/inv.c
~/detsim-F/harness/bin/tracesample --trace /tmp/t.tr --seed 1 \
  --disk-errno EIO@10,15 -- ./kvd2i_m0 ops.seed | grep -E 'INVARIANT|INVSTAT'
./wb scan --bin ./kvd2i_m0 --ops ops.seed --n 150 --rng 7 --out scan_m0.json
```

## 5b. Formal definitions

The five invariants of `inv.cpp` are written as Lean predicates in
`formal/Oracle.lean` (definitions, checker soundness/completeness, mutant
witnesses, replay link); the line-by-line mapping to `inv.cpp` is in
[`docs/oracle-invariants.md`](../docs/oracle-invariants.md).

## 6. What this does / does not give

Does:
- one FTLC-compiled oracle library reusable across workloads via four callbacks;
- per-invariant evaluation and violation counts (`INVSTAT`) plus machine-readable scan JSON;
- demonstrated sensitivity and specificity: each invariant catches its own bug class,
  clean workloads produce zero false positives under 100–150 random fault plans.

Does not:
- cover concurrency/race invariants (single-threaded workloads only);
- detect semantic corruption that leaves all four callbacks identical (e.g. a wrong but
  internally consistent value check — add a workload-specific invariant callback for that).

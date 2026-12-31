# detsim-seed v1 — the seed format

One text event list is the seed for every layer: the ptrace tracer
(`tracesample --seedfile`), the in-process effect-table API (`detsim_trace.h`), the
coverage loop (`covloop`), and the deterministic scheduler (`sched.pick`).

It is hashable, diffable and mutable at the **event** level (not bytes), so a failing
seed can be saved, minimized, reviewed and replayed.

## Grammar

Line-oriented; `#` starts a comment line; one event per line, `key=value` tokens in any
order.

```
# detsim-seed v1 seed=1
clock.jump at=7 ms=5000                              # virtual clock jumps once when trace seq >= at
disk.errno at=10 errno=EIO ops=write,fsync count=1   # ops bits/names: write 1 fsync 2 open 4 read 8; count 0 = unlimited
net.loss   at=1  pct=25                              # active from seq >= at (last matching event wins)
net.delay  at=1  ms=5                                # active from seq >= at
sched.pick at=3  actor=2                             # serial scheduler: at decision point 3 run tracee #2
effect.rand at=4 value=deadbeef                      # lane-A effect table response (tracer ignores it)
```

Seed number: the `seed=<n>` in the header comment (or a `seed <n>` line). Default `1`.

| event | fields | meaning |
|---|---|---|
| `clock.jump` | `at`, `ms` | jump the virtual clock by `ms` once at/after trace sequence `at` |
| `disk.errno` | `at`, `errno`, `ops` (mask/names), `count` | inject `errno` on disk syscalls at/after `at`; `ops` picks which (write/pwrite 1, fsync/fdatasync 2, open/openat 4, read/pread 8, default 15); `count` = how many times, 0 = unlimited |
| `net.loss` | `at`, `pct` | deterministic packet loss percentage on socket calls from `at` |
| `net.delay` | `at`, `ms` | wall-clock delay per socket call from `at` |
| `sched.pick` | `at`, `actor` | serial scheduler: at decision point `at`, run tracee ordinal `actor` (implies follow/serial mode) |
| `effect.*` | `at`, `value` | in-process (lane A) effect table response; parsed and hashed, ignored by the tracer |

`errno` accepts a name (`EIO`, `ENOSPC`, `EACCES`, `EPERM`, `ENXIO`, `EINTR`, `EBUSY`,
`EROFS`, `ENOMEM`, `EFBIG`, `EPIPE`, `EINVAL`, …) or a number. `ops` accepts a number or
a comma/plus-separated list of `write,fsync,open,read`.

## Canonical form and hash

- Canonical text = `seed=<n>\n` followed by canonical event lines sorted by `(at, line)`.
- Canonical line normalises numbers and fixes the key order:
  - `clock.jump at=7 ms=5000`
  - `disk.errno at=10 count=1 errno=5 ops=15`
  - `net.loss at=1 pct=25`
  - `net.delay at=1 ms=5`
  - `sched.pick actor=2 at=3`
  - `<effect.op> at=4 value=<v>`
- Hash = **FNV-1a 64** over the canonical text, 16 lowercase hex digits.
- The Python implementation is `seed/detsim_seed.py`; the C twin lives in
  `harness/src/detsim_ptrace.c` (`ds_plan_load_file` / `ds_plan_hash`) and
  `harness/src/detsim_trace.h` (`dt_seed_load`). Both are checked to produce the same
  hash in `harness/tests/sanity.sh` test 7 / 7c.

## Where the hash lands

Every trace starts with:

```
# detsim-trace v1 seed=<n> plan=<16-hex> lane=<ptrace|inproc|seccomp_notif>
```

and fired plan events are written as un-hashed `# seed-event <canonical line>` lines.
A trace therefore names the exact seed that produced it (changed `# hash=` lines do not
invalidate old diffs).

## CLI

```sh
python3 seed/detsim_seed.py hash    FILE       # canonical hash (hex)
python3 seed/detsim_seed.py show    FILE       # canonical text
python3 seed/detsim_seed.py diff    A B        # multiset +/- canonical lines
python3 seed/detsim_seed.py mutate  FILE --rng N [--out FILE]
python3 seed/detsim_seed.py frombytes HEX      # legacy 16-byte plan -> seed file
python3 seed/detsim_seed.py json    FILE
```

or through the CLI wrapper:

```sh
wb seed new --seed 7 --disk-errno EIO@10,15,count=1 --clock-jump 5000@1 --out fault.seed
wb seed show fault.seed
wb seed hash fault.seed
wb seed check fault.seed
wb seed diff a.seed b.seed
wb seed mutate a.seed --rng 3 --out b.seed
```

Backward compatibility: the legacy flags (`--disk-errno`, `--net-loss`, `--net-delay`,
`--clock-jump`, `--fault-at`) are converted into equivalent events by the tracer, and
`--seed N` with an empty seed file is the same as `# detsim-seed v1 seed=N` with no events.

## Examples

`seed/examples/fault.seed`:

```
# detsim-seed v1 seed=1
# disk fault + clock jump plan (what --disk-errno EIO@10,15 --clock-jump 5000@1 used to be)
disk.errno at=10 errno=EIO ops=15 count=1
clock.jump at=1 ms=5000
```

`seed/examples/sched_interleave.seed` drives the deterministic scheduler in `sched2`
(LOG `ABABABABABAB` vs round-robin `AAAAAABBBBBB`).

See `seed/REPORT.md` for the original measurements and the full C/Python hash check.

## Formal contract

The parser, canonicalisation and FNV-1a hash above are formalised in Lean 4
(`formal/Seed.lean`): termination, token/buffer bounds, sort agreement between
the Python `sorted()` and the C insertion sort, and C-chunked = Python
single-buffer FNV-1a (`seedHashC_eq`). `formal/SeedMain.lean` builds
`seedhash`, and `formal/diff_seed_hash.py` cross-checks it against
`seed/detsim_seed.py` (200/200 on the repo corpus + fuzz + legacy plans).
Run `make formal` from the repo root.

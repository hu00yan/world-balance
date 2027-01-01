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

**Strict parsing (fail-closed).** A line that names an unknown event op, a token the op does
not take, or a value that is not an integer is a parse error, not a silently ignored token:
`wb seed` exits 2 with the line number, `Seed::loads` returns `ok=false` with empty events,
and both the ptrace tracer and the lane-A seed loader refuse the file. This matters for
compilers that consume other tools' YAML — silently dropping `pct=50` would turn a 50 %
flicker into a 100 % outage, and an unknown op would hash as `<op> at=<at> value=` (two
different faults, one hash). `effect.*` ops keep their open `value` field.

| event | fields | meaning |
|---|---|---|
| `clock.jump` | `at`, `ms`, `until` | jump the virtual clock by `ms` once at/after trace sequence `at` |
| `disk.errno` | `at`, `errno`, `ops` (mask/names), `count`, `pct`, `path`, `until` | inject `errno` on disk syscalls at/after `at`; `ops` picks which (write/pwrite 1, fsync/fdatasync 2, open/openat 4, read/pread 8, default 15); `count` = how many times, 0 = unlimited; `pct` = probability drawn from `hash(seed,seq)%100 < pct` (absent = always); `path` = glob on the opened path (fd→path resolved from `open`) |
| `net.loss` | `at`, `pct`, `until` | deterministic packet loss percentage on socket calls from `at` |
| `net.delay` | `at`, `ms`, `until` | from `at`, each socket call advances the virtual clock by `ms` (deterministic, no wall sleep); trace records `FAULT=net_delay advance_ns=<ns>` |
| `sched.pick` | `at`, `actor` | serial scheduler: at decision point `at`, run tracee ordinal `actor` (implies follow/serial mode) |
| `proc.kill` | `at`, `actor`, `count`, `signal` | deliver `signal` (SIGKILL default) to tracee ordinal `actor` (0 = root) at sequence point `at` |
| `proc.pause` | `at`, `actor`, `until` | no progress inside `[at, until)`: the sequence skips the window (seq becomes `until`) and the tracee resumes there; an open-ended pause (no `until`) is ignored |
| `effect.*` | `at`, `value` | in-process (lane A) effect table response; parsed and hashed, ignored by the tracer |

**`until=<seq>` (any event)** closes the window: the event is active only for `at ≤ seq < until`.

**`pct`** is a pure function of `(seed, seq)`: `fnv1a(seed_le64 ‖ seq_le64) % 100 < pct` — never a
shared PRNG, so a decision is reproducible from the seed alone (and a new `seed=` gives a new draw).

Canonical lines (v1.1 — the optional suffixes are appended only when present, so every v1 seed
keeps its hash):

```
clock.jump at=12 ms=9900000 until=20
disk.errno at=10 count=0 errno=5 ops=3 path=/var/run/data/test pct=50 until=40
net.loss at=1 pct=25 until=30
net.delay at=1 ms=5 until=30
sched.pick actor=2 at=3
proc.kill at=25 actor=0 count=1 signal=9
proc.pause at=3 actor=0 until=9
```

`signal` accepts a name (`SIGKILL`, `SIGTERM`, `SIGINT`, `SIGHUP`, `SIGQUIT`, `SIGABRT`, `SIGUSR1`,
`SIGUSR2`, `SIGSEGV`, `SIGPIPE`) or a number and canonicalises to the number.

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
- The canonical implementation is **C++23**: `src/wb/seed.cpp` (used by `wb` and the
  coverage loop). The C twin lives in `harness/src/detsim_ptrace.c` (`ds_plan_load_file` /
  `ds_plan_hash`) and `harness/src/detsim_trace.h` (`dt_seed_load`); both are checked to
  produce the same hash in `harness/tests/sanity.sh` test 7 / 7c. `seed/detsim_seed.py`
  is kept as a reference twin used by that sanity test; `wb seed` uses the C++ parser and
  produces the same hashes (`f5ec4006991fe821` for `examples/fault.seed`).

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
wb seed new --seed 7 --disk-errno EIO@10,15,count=1 --clock-jump 5000@1 --out fault.seed
wb seed show fault.seed
wb seed hash fault.seed
wb seed check fault.seed
wb seed diff a.seed b.seed
wb seed mutate a.seed --rng 3 --out b.seed
wb seed frombytes HEX          # legacy 16-byte plan -> seed file
wb seed from-chaosmesh CR.yaml -o fault.seed   # compile a Chaos Mesh experiment

# v1.1 events straight from the CLI
wb seed new --seed 7 --disk-errno EIO@10,15,count=1,pct=50,path=/x \
    --clock-jump 5000@1,until=9 --proc-kill 25,signal=SIGTERM --proc-pause 3,until=9
```

`wb seed from-chaosmesh` maps TimeChaos `timeOffset` → `clock.jump`, NetworkChaos `loss`/`delay`
→ `net.loss`/`net.delay`, IOChaos `fault` → `disk.errno` (with `pct`/`path`), PodChaos
`pod-kill`/`container-kill` → `proc.kill`; the anchor is the annotation `wb.dev/at` and
`wb.dev/until` closes the window. Anything else is refused with a reason (exit 2).

(Reference twin: `python3 seed/detsim_seed.py hash|show|diff|mutate|frombytes|json FILE`.)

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
`seed/detsim_seed.py` (all cases agree on the repo corpus + fuzz + legacy plans; 199/199 at the time of writing).
Run `make formal` from the repo root.

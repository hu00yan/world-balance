# Observation-leak gate

Real-application pilots repeatedly surfaced the same class of nondeterminism:
host state leaking into the trace digest or into program-visible values. `make
leak-gate` keeps a minimal probe for each class and requires `wb run --seed 7
--repeat 2` to return `RESULT: MATCH`.

```sh
make leak-gate
# == leak gate summary: 10 passed, 0 failed   (egress-a, 2027-01-01)
```

The probes live in `harness/tests/leak_gate/` and are compiled with FTLC by
`harness/tests/leak_gate.sh`; `threads_probe` is run with `--sched` and
`cwd_probe` with `--fresh-cwd`.

| leak class | probe | status (egress-a) | how it is closed |
|---|---|---|---|
| PID/TID in returns and output | `pid_probe` | **PASS** `e8bbfc6050fcfdc` | `getpid`/`getppid`/`gettid` return tracee ordinals; `args=none` in the trace |
| `/proc` content | `proc_probe` | **PASS** `d4e2b253446f272d` | `/proc/meminfo` and `/proc/*/stat` (including `/proc/stat`) read digests are `data=proc` |
| Random syscalls and auxv | `random_probe` | **PASS** `a8e839d66463f33b` | seeded `getrandom`, seeded `/dev/urandom` reads, deterministic exec `AT_RANDOM` bytes |
| Random instructions | (no probe; open) | **OPEN** | libstdc++ `std::random_device("default")` uses RDRAND/RDSEED; ptrace cannot trap instructions and AMD `ARCH_SET_CPUID` returns `ENODEV` (DuckDB witness in `docs/apps/duckdb.md`) |
| Clock/time | `time_probe` | **PASS** `c4faef4bb10d484e` | vDSO patched to kernel syscalls + virtual clock |
| AF_UNIX sockaddr padding | `sockaddr_probe` | **PASS** `885e06fd3df010f3` | `digest_sockaddr` hashes family/path only through NUL |
| SysV shm ids | `shm_probe` | **PASS** `3281d1a388288cf7` | shm ids mapped to run-local ids; `shmat` pointer return normalized |
| Pointer-valued returns | `ptr_probe` | **PASS** `9a1218e3e7af2223` | `mmap`/`brk`/`mremap`/`shmat` returns normalized to the pointer sentinel |
| CWD paths | `cwd_probe` | **PASS** `7951c6742e7161c9` | cwd emits `<cwd>`; relative paths are basename-normalized |
| Thread startup order | `threads_probe --sched` | **PASS** `70fe61b6547739f6` | serial scheduler orders tracees/threads deterministically |
| Unused syscall arguments | `unused_args_probe` | **PASS** `6c30ef00d2935f38` | per-syscall `ds_syscall_nargs`; `clock_getres` opaque clock ids normalize to `clk=opaque` |

## Residual gaps

- **RDRAND/RDSEED instructions** are not covered by the gate; this is the
  remaining DuckDB `random()` divergence (not a syscall leak). Use explicit
  seeding or a CPU model without those flags when a target's RNG depends on
  `std::random_device`.
- `/proc` and `/sys` files outside `/proc/meminfo` and `/proc/*/stat` are not
  generically sanitized. If a new workload reads host CPU accounting or
  `/proc/<pid>/status`, add it to the normalization list and a matching probe.
- Multithreaded workloads still need `--sched`; without it the follow-mode
  non-serial path races on `clone3`/thread-start ordering.
- Host pointer values are normalized only for the listed syscall families; a
  new syscall returning an address-like value should get a probe here.

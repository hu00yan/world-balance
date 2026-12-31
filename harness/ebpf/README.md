# eBPF syscall tracing path — blocked on the boxd VM kernel

**Verdict: the boxd machines (egress-a and egress-b, both `6.18.0-boxd6`) cannot load any
BPF program type that observes syscalls.** Only networking BPF types are compiled in.
`ebpf/probe-output.txt` is the captured probe run (`sudo ./bin/bpf_probe`):

```
type  1 SOCKET_FILTER (control)      LOAD OK
type  2 KPROBE                       REJECTED (EINVAL: type not enabled)
type  5 TRACEPOINT                   REJECTED (EINVAL: type not enabled)
type  7 PERF_EVENT                   REJECTED (EINVAL: type not enabled)
type 17 RAW_TRACEPOINT               REJECTED (EINVAL: type not enabled)
type 24 RAW_TRACEPOINT_WRITABLE      REJECTED (EINVAL: type not enabled)
type 26 TRACING (fentry/fexit)       REJECTED (EINVAL: type not enabled)
type 28 EXT                          REJECTED (EINVAL: type not enabled)
type 29 LSM                          REJECTED (EINVAL: type not enabled)
type 31 SYSCALL                      REJECTED (EINVAL: type not enabled)

/sys/kernel/btf/vmlinux: ABSENT (no BTF -> no fentry/fmod_ret)
/sys/kernel/tracing:     ABSENT (tracefs not mounted; mount -t tracefs fails: EPERM)
/sys/kernel/debug/tracing: ABSENT
perf PMUs: kprobe=no tracepoint=no uprobe=no cpu=yes software=yes
```

Supporting facts gathered on egress-a (root via `sudo -n`, CapEff = `000001ffffffffff`):
- `bpf(2)` works for maps (`BPF_MAP_CREATE` returns an fd) and SOCKET_FILTER/SCHED_CLS/XDP
  program types load, so the syscall and capabilities are fine — it is the *tracing* program
  types that are not built into this kernel.
- `/proc/kallsyms` has no `__tracepoint_sys_enter` (only `__start/__stop___tracepoints_ptrs`),
  no `register_kprobe`; only 2 `__tracepoint*` symbols total.
- No BTF anywhere (`/sys/kernel/btf` absent) → no fentry/fexit/fmod_ret trampolines, so
  even if kprobes existed, return-value rewriting (`fmod_ret`) is impossible.
- `bpftrace -l 'tracepoint:syscalls:*'` → "tracepoint not found".
- egress-b has the same kernel (`6.18.0-boxd6`, same 2 tracepoint symbols, no BTF).

So there is no attach point (tracepoint / raw_tracepoint / kprobe / perf_event / fentry)
and no way to return seed-derived values from BPF on this host. That part of the request is
not deliverable on boxd until the VM image ships a kernel built with `CONFIG_BPF_EVENTS`
(+ `CONFIG_KPROBES` / `CONFIG_FTRACE` / BTF for fmod_ret).

## What was built instead: the same trace format from seccomp user-notification

The only kernel-side, low-overhead syscall interception available on this kernel is
`seccomp(SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER)` +
`SECCOMP_RET_USER_NOTIF`. `src/fasttrace.c` (built as `bin/fasttrace`) uses it:

- cBPF filter (hand-assembled, no clang) notifies on: read/write/open/close/pwrite64/pread64/
  openat/clock_gettime/gettimeofday/time/getrandom/nanosleep/clock_nanosleep/pause/
  socketpair/sendto/recvfrom/connect/bind/listen/accept/accept4/fsync/fdatasync/futex/
  epoll_wait/epoll_pwait/socket/unlink/unlinkat.
  (`sendmsg/recvmsg/execve/exit_group` are deliberately not filtered: the first is used to
  pass the listener fd before exec and the rest would deadlock the pre-exec setup.)
- the supervisor answers `clock_gettime/gettimeofday/time/getrandom/nanosleep` directly with
  the same virtual clock + seeded RNG as `tracesample` (the syscall never executes), and
  `SECCOMP_USER_NOTIF_FLAG_CONTINUE`s everything else while reading args/buffers via
  `process_vm_readv` for digests.
- vDSO `clock_gettime/gettimeofday/time` is patched once at exec (a brief ptrace stop, then
  `PTRACE_DETACH`) so those reads hit the syscall path and therefore the filter.
- writes the same `seq|name|detail|ret` trace format; for real (continued) syscalls `ret` is
  `NA` because user-notif only sees entries, not returns.

Determinism verified: same seed → identical trace hash and identical workload checksum to
the ptrace tracer (`6538532bcdf82d3f`, ops=5), seed 2 diverges at `getrandom` (event 6).

### Measured overhead (same binary, same workload, egress-a)

`speedbench --ops 2000 --target ./bin/target`:

| path | wall | throughput | per op | vs ptrace |
|---|---|---|---|---|
| native (no tracer) | 7.3 ms | 274 845 ops/s | 3.6 µs | — |
| ptrace (`tracesample`) | 520 ms | 3 844 ops/s | 260 µs | 1.0× |
| seccomp user-notif (`fasttrace`) | 236 ms | 8 478 ops/s | 118 µs | **2.2× faster** |

5 000-op JSON run: ptrace 4 099 ops/s vs fast 6 619 ops/s (1.61× faster; native 252 892
ops/s). The fast path is still ~32× slower than native because every traced syscall costs a
notification round-trip to the supervisor (about 20 µs), so **it does not replace ptrace as
a way to remove the speed bottleneck** — it only halves it and cannot inject faults.

### If the boxd image gets a tracing-capable kernel

The trace format and the userspace parts (`tracediff`, `snapbranch`, `speedbench`,
`detsim_trace.h`) are ready for a BPF path. What would replace `tracesample`:
raw_tracepoint `sys_enter`/`sys_exit` programs feeding a `BPF_MAP_TYPE_RINGBUF`, a user
supervisor formatting lines, and `bpf_override_return`/fmod_ret or a kprobe+`probe_write_user`
on `__x64_sys_clock_gettime|gettimeofday|getrandom` for the seed-derived values. Expected
cost is sub-µs per event; nothing here can be measured on `6.18.0-boxd6`.

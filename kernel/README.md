# kernel — deterministic time, RNG and scheduling below userspace

These are the measured kernel-side pieces. They need a Linux 6.12.99 tree and QEMU/KVM
(the original runs were on the crew's `egress-a` box, hence the `/home/boxd/...` paths in the
scripts). Everything of ours is FTLC-compiled; only the Linux kernel itself is built with
its own toolchain (a freestanding kernel cannot be built by FTLC).

| dir | what it does | measured result |
|---|---|---|
| `laneA/` | the kernel-level deterministic layer: **vDSO/timekeeping patch** (`src/apply_patches.py`), **eBPF raw-tracepoint loader** (`src/bpfdet.c`), fmod_ret probe (`src/bpfmodret.c`), and the **E2 FTLC-only sched_ext struct_ops loader** (`src/scxraw.c`, `src/build_e2.sh`, `src/init_e2`) | patched 6.12.99: glibc `busybox date` reads virtual time on all clocksources, two boots diff IDENTICAL; raw-tracepoint path also works on stock Ubuntu 6.8 (+46–55 % per syscall); E2 loads a FIFO sched_ext scheduler with raw `bpf()` and no clang/libbpf |
| `a3/` | kernel deterministic RNG: per-task SplitMix64 stream keyed by seed for `getrandom(2)`, `/dev/urandom`, `get_random_bytes`, `get_random_u{8,16,32,64}`; `global`/`optin` scope; `/proc/<pid>/detsim_rng` | seed controls stream (3 boots identical, different seed differs, baseline differs); **faster than CRNG**: −24 % per getrandom syscall, −90 % kernel `get_random_bytes` |
| `ebpf/` | capability probes: which BPF program types a kernel allows (raw tracepoint vs fmod_ret vs struct_ops), hand-written BPF bytecode loader | boxd 6.18: networking only; Ubuntu 6.8: raw tracepoint yes, fmod_ret whitelist only `__do_sys_ni_syscall`; 6.17: sched_ext present |
| `a2/` | round-1 sched_ext study (`detsched.bpf.c`, `scxload2.c`, `scxrun.py`) | provenance only; E2 in `laneA/` is the working loader |
| `a4/` | whole-guest integration: vDSO patch + kernel RNG + raw-tp clock + syscall-boundary `time()` hook (`__x64_sys_time` fmod_ret) + sleep-skip + sched_ext FIFO in one boot (`src/detsim_eff.c`, FTLC) | 100/100 identical hash full stack; six ablations nondeterministic (`a4/README.md`); with `mitigations=off pti=off` 0.62× host native (`../speed/RESULTS.md`) |

Read `laneA/DESIGN.md` first: it has the capability table (eBPF vs kernel source),
the algebraic-effect model and the honest "what eBPF cannot do" list (vDSO has no eBPF
hook; error-injection whitelist; SMP/interrupt timers).

Full repro commands are in `laneA/README.md`, `a3/README.md`, `laneA/DESIGN.md`
(Rounds 2–4), and `ebpf/README.md`.

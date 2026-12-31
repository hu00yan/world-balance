# detsim E handoff — eBPF kernel determinism spike

Everything here was run on the boxd machine `egress-a` (same filesystem as
`/home/boxd/ebpf-spike`).

## boxd kernel capability probe

`probe3.py` (run as root: `sudo python3 probe3.py`) loads a 2-instruction BPF program with every
program type via the raw `bpf()` syscall and prints the resulting fd or errno.

Observed on 6.18.0-boxd6:
- loaded: SOCKET_FILTER(1), SCHED_CLS(3), XDP(6)
- EINVAL: KPROBE, TRACEPOINT, RAW_TRACEPOINT, CGROUP_SKB, TRACING/fmod_ret, EXT, STRUCT_OPS, LSM, SYSCALL
- /sys/kernel/btf missing, tracefs missing, kprobe PMU missing, /sys/kernel/sched_ext missing.

## Ubuntu VM fmod_ret test (nested KVM on egress-a)

Files in `vm/`:
- `loader.c` — static test binary (libbpf 1.3) that loads/attaches `*.bpf.o`, checks syscall
  returns, and benchmarks raw `SYS_clock_gettime` / vDSO `clock_gettime` cycles.
- `cgt.bpf.c` (fmod_ret on `__x64_sys_clock_gettime`, returns -1234), `cgt0.bpf.c`
  (returns 0 -> pass-through), `gr.bpf.c`, `gtod.bpf.c`, `tsec.bpf.c`, `kget.bpf.c`,
  `kmono.bpf.c`, `rand64.bpf.c`, `rand32.bpf.c`, `pid.bpf.c`, `realsec.bpf.c`,
  `ktime.bpf.c`.
- `init` — busybox init for the initramfs; dumps BTF/error_injection checks then runs `/tests`.
- `build.sh` — compiles the BPF objects with `clang -target bpf`, statically links the loader,
  builds `initrd.cpio.gz` and boots QEMU (`-enable-kvm -cpu host -m 1024 -smp 1`).

To reproduce: copy `vm/` to `~/ebpf-spike/vm`, put a BTF-enabled Ubuntu kernel vmlinuz at
`~/ebpf-spike/kimg-vmlinuz`, `bash vm/build.sh`.

Kernels used: Ubuntu 6.8.0-163-generic (fmod_ret tests) and 6.17.0-5-generic (sched_ext check:
`/sys/kernel/sched_ext` present, state disabled, 549 scx symbols).

Results are in `../reports/jam_01MB5EGKGRDYPYRK3AMMWAFK9C.md` and `logs/`.

## Clean-room path (FTLC + hand-written BPF bytecode)

`raw2/raw2.c` (built with `~/ftlc`, no gcc/clang, no libbpf): raw-tracepoint `sys_exit` program,
hand-written instruction array, `bpf_probe_read_kernel` + `bpf_probe_write_user` to overwrite the
user buffer of `clock_gettime`/`getrandom`. `raw2/build.sh` compiles and boots the same Ubuntu
6.8 VM (`../kimg-vmlinuz`). Result: clock 1700000000.654308200 (identical on repeats), random
7856341200000000 (identical), overhead +40.3% / +39.8%.

`raw2/fmod_ret_raw.c`: pure raw-syscall fmod_ret loader (FTLC, hand-written bytecode, in-memory
`/sys/kernel/btf/vmlinux` parse, hand-built program BTF). `BPF_MODIFY_RETURN` is 26 (not 27).
Reproduces: clock_gettime wrapper -1234 -> errno 1234 (buffer untouched); pass-through overhead
+623 cyc/+30.8%, 1.64M -> 1.23M calls/s; ktime_*/get_random_* rejected `is not modifiable`.

# Lane A — eBPF kernel determinism spike (repro)

## What is here
- `DESIGN.md` — the kernel-level deterministic-layer design, eBPF-vs-kernel-source table,
  algebraic-effect model, milestones.
- `src/bpfdet.c` — FTLC-compiled loader with hand-written eBPF bytecode: raw tracepoint
  programs on `sys_enter` / `sys_exit` that make `clock_gettime` and `getrandom`
  deterministic at the syscall boundary; includes benchmarks and vDSO test.
- `src/t_clock.c`, `src/t_rand.c`, `src/init`, `src/build_initrd.sh` — test programs,
  initramfs init, QEMU boot script.
- `results/boot.log` — full guest console log of the final run.

## Repro (everything on egress-a; no egress-b needed)

```sh
# one-time: kernel + busybox on egress-a (Ubuntu 6.8 generic, has BTF/kprobes/tracefs)
mkdir -p /home/boxd/detsimA && cd /home/boxd/detsimA
curl -sO http://archive.ubuntu.com/ubuntu/pool/main/l/linux/\
linux-image-unsigned-6.8.0-163-generic_6.8.0-163.163_amd64.deb
dpkg-deb -x linux-image-unsigned-6.8.0-163-generic_6.8.0-163.163_amd64.deb kimg
apt-get download busybox-static && dpkg-deb -x busybox-static*.deb bb

# compile (FTLC only; no clang/gcc used anywhere)
~/ftlc -O2 -o bpfdet bpfdet.c
~/ftlc -O2 -o t_clock t_clock.c
~/ftlc -O2 -o t_rand t_rand.c

# build initramfs + boot the guest (QEMU/KVM), console log -> boot.log
./build_initrd.sh

# determinism check: two boots, deterministic lines must be identical
for i in 1 2; do ./build_initrd.sh >/dev/null; \
  sed -n "/=== ebpf attached/,\$p" boot.log | tr -d "\r" | \
  grep -E "^  vDSO 1700|getrandom\(" > det_run$i.txt; done
diff det_run1.txt det_run2.txt && echo IDENTICAL
```

## Result summary (details in DESIGN.md, raw lines in results/boot.log)

- eBPF raw-tracepoint rewrite of `clock_gettime` + `getrandom` works on stock Ubuntu 6.8
  (BTF + tracefs + trampolines, no kernel patch); two boots diff IDENTICAL.
- Cost: clock 1868 -> 2743 cyc/op (+46–55 % across boots), getrandom 2182 -> 3274 cyc/op (+46–50 %)
  (two global raw-tracepoint programs; every syscall pays a few hundred cycles).
- vDSO fails to be intercepted (glibc `busybox date` stays real across all clocksources)
  -> kernel patch needed.
- fmod_ret/override_return whitelist on stock 6.8 is only `__do_sys_ni_syscall`
  -> cannot override `ktime_*`/`getrandom` returns without a kernel source patch.
- egress-a's own boxd 6.18 kernel has no BTF/kprobes/tracefs/sched_ext -> the spike runs in
  a QEMU/KVM guest with a stock Ubuntu kernel on egress-a.

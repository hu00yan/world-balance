# Clean-room verification (2026-12-31, egress-a, Linux 6.18.0-boxd6 x86_64)

Run of the exact commands in `skills/world-balance/SKILL.md` on a fresh archive of the
repo (`git archive` → `~/wb-clean`), FTLC 0.4.22 (and re-built with 0.5.9 — the release CI
downloads). Everything below is captured output, not paraphrase.

## Step 0 — build and doctor

```
$ ./wb doctor --build
...
== oracle workloads
built oracle/bin/{logq,kvd2i_m0..m4}
== covloop workload
built covloop/bin/kvd3
[OK  ] python                           3.12.3
[OK  ] platform                         Linux/x86_64
[OK  ] ftlc                             /home/boxd/ftlc — ftlc 0.4.22 (x64-linux)
[OK  ] build                            built harness, oracle and covloop binaries
[OK  ] harness binaries                 harness/bin/{tracesample,tracediff,target,...}
[OK  ] oracle workload                  oracle/bin/kvd2i_m0
[OK  ] covloop workload                 covloop/bin/kvd3
[OK  ] ptrace trace self-test           MATCH events=27 hash=9517db9477d84294 exit_A=0 exit_B=0
[OK  ] kernel caps (advanced, optional) btf=no tracefs=no sched_ext=no kcov=no

doctor: READY — run `wb run --seed 7 -- ./your-binary args`
```

## Step 1 — deterministic regression

```
$ ./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
seed   7  plan=0b05667c08e0cfc2  events=0
outdir /home/boxd/wb-clean/.wb/runs/run-20261231-090714
rep1   exit=0   events=39   hash=3b4ace0f8e3801d8 events=39 exit=0
rep2   exit=0   events=39   hash=3b4ace0f8e3801d8 events=39 exit=0
diff  rep1 vs rep2: MATCH events=39 hash=3b4ace0f8e3801d8 exit_A=0 exit_B=0
RESULT: MATCH
```

## Step 2 — fault injection + oracle

```
$ ./wb seed new --seed 1 --disk-errno EIO@10,15,count=1 --out .wb/fault.seed
.wb/fault.seed hash=4e07f78c37fbabb8
# detsim-seed v1 seed=1 hash=4e07f78c37fbabb8
disk.errno at=10 errno=EIO ops=write,fsync,open,read count=1

$ ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile .wb/fault.seed --expect atomicity
bin    oracle/bin/kvd2i_m0
seed   1  plan=4e07f78c37fbabb8
exit   0
INVSTAT checks atomicity=1 durability=1 recovery_consistency=1 monotonicity=15 idempotence=1 fires atomicity=1 durability=1 recovery_consistency=0 monotonicity=0 idempotence=0
fires  atomicity=1 durability=1
RESULT: PASS — expected invariant(s) fired: atomicity

$ ./wb oracle --bin oracle/bin/logq --ops oracle/seeds/lq.seed --seed 1 \
    --forbid atomicity,durability,recovery_consistency,monotonicity,idempotence
INVSTAT checks atomicity=0 durability=2 recovery_consistency=3 monotonicity=11 idempotence=3 fires atomicity=0 durability=0 recovery_consistency=0 monotonicity=0 idempotence=0
fires  none
RESULT: PASS — no forbidden invariant fired
```

## Step 3 — coverage loop

```
$ ./wb covloop --iters 100 --reps 1 --arms covbh,blind --out /tmp/results_seed.json
[seed] init hash=5095a5745dece7e9: 24 cov ids, bh=10c40fc5bb694f2f, violations=0; deterministic rerun OK
[seed] rep=0 arm=covbh  cov= 38 corpus=  8 behaviors=   8 viol=yes@11 time=0.2s
[seed] rep=0 arm=blind  cov= 34 corpus=  1 behaviors=   4 viol=yes@13 time=0.5s
wrote /tmp/results_seed.json
```

## Step 4 — install into a fresh repo and run from there

```
$ ~/wb-clean/wb install --into ~/myrepo --with-skill --with-ci
installed -> tools/world-balance
skill     -> .agents/skills/world-balance/SKILL.md
ci        -> .github/workflows/world-balance.yml

$ cd ~/myrepo && ./tools/world-balance/wb doctor --build
doctor: READY — run `wb run --seed 7 -- ./your-binary args`

$ ./tools/world-balance/wb run --seed 7 -- ./tools/world-balance/harness/bin/target transact data.bin 5
diff  rep1 vs rep2: MATCH events=39 hash=be5e2e9ebc7fa74e exit_A=0 exit_B=0
RESULT: MATCH
```

## CI template sanity

- The FTLC install step of `ci/world-balance.yml` (latest.txt → checksums.txt → sha256 → version)
  ran on egress-a: `ftlc latest: 0.5.9`, `checksum OK`, `ftlc 0.5.9 (x64-linux)`.
- `FTLC=<0.5.9> ./wb build` succeeds and `wb doctor` reports READY (the CI compiler version).
- `formal`: `lake build` from this repo copy → `Build completed successfully (4 jobs)`
  (Lean 4 v4.36.0, no `sorry`).

## QEMU snapshot / time travel addition (commit 82f7795)

- `qemu/b/qemu-8.2.2-detsim-b.patch` + `qemu/snapshot-time-travel.md` added (lane B
  measured `H_record == H0 == H1 == H2`, single vCPU, patched QEMU 8.2.2, `loadvm` after
  QMP `stop`).
- `wb doctor` now prints an informational QEMU line; on egress-a:
  `[OK] qemu (optional, VM snapshot) /usr/bin/qemu-system-x86_64 — QEMU emulator version
  8.2.2 (Debian 1:8.2.2+ds-0ubuntu1.20); time travel needs the patched 8.2.2 build
  (qemu/snapshot-time-travel.md)`. Patched build exists on egress-b at
  `~/qemu-8.2.2/build/qemu-system-x86_64` (`QEMU emulator version 8.2.2`).
- After the change the clean-room flow still passes: `wb doctor` → READY,
  `wb run --seed 7 -- ./harness/bin/target transact data.bin 5` → `RESULT: MATCH`.

## QEMU device determinism addition (lane B3, docs only)

- `qemu/b3/` (README, `src/` drivers, `logs/` 31 serial logs, `b3-logs.tgz`),
  `qemu/devices.md` (table + per-face commands + the `sleep=off` + `rr=record` input-drop
  trap), linked from `qemu/README.md`, root `README.md` and `SKILL.md`.

## C++23 migration verification (2026-12-31, egress-a, FTLC 0.4.22)

Built with `make all` (C++23 `wb` from `src/wb/*.cpp`, oracle/workloads in `oracle/*.cpp`,
`covloop/workload/kvd3.cpp`; harness stays C). Re-run of the whole skill flow:

```
$ ./wb seed hash seed/examples/fault.seed          -> f5ec4006991fe821   (matches Python twin)
$ ./wb seed hash seed/examples/lanea.seed          -> 1fee1847135af415
$ ./wb seed hash seed/examples/sched_interleave.seed -> d0d47c591c9925fc
$ ./wb seed new --seed 7 --disk-errno EIO@10,15,count=1 --clock-jump 5000@1
  # detsim-seed v1 seed=7 hash=f438bc0e47053b03
  clock.jump at=1 ms=5000
  disk.errno at=10 errno=EIO ops=write,fsync,open,read count=1
$ ./wb doctor                                      -> doctor: READY
  [OK] runtime  C++23 / FTLC single binary
  [OK] ptrace trace self-test  MATCH events=27 ...
$ ./wb run --seed 7 -- ./harness/bin/target transact data.bin 5
  rep1/rep2 events=39 hash=a52c741256eed493 ; RESULT: MATCH
$ ./wb oracle --bin oracle/bin/kvd2i_m0 --ops oracle/seeds/ops.seed --seedfile seed/examples/fault.seed --expect atomicity
  INVSTAT checks atomicity=1 ... fires atomicity=1 durability=1 ; RESULT: PASS
$ ./wb oracle --bin oracle/bin/logq --ops oracle/seeds/lq.seed --seed 1 --forbid ...
  fires none ; RESULT: PASS
$ ./wb scan --bin oracle/bin/kvd2i_m1 --ops oracle/seeds/ops.seed --n 20 --rng 7
  plans_hit {"atomicity": 3, "durability": 14, ...}
$ ./wb covloop --iters 100 --reps 1 --arms covbh,blind
  [seed] init hash=5095a5745dece7e9: 24 cov ids ... deterministic rerun OK
  [seed] rep=0 arm=covbh cov=34 corpus=14 behaviors=14 viol=yes@21
  [seed] rep=0 arm=blind cov=37 corpus= 1 behaviors= 5 viol=yes@12
$ ./wb install --into ~/myrepo2 --with-skill --with-ci
  built -> tools/world-balance/wb ; doctor READY ; run RESULT: MATCH
```

## SPEED + A4 additions (2026-12-31)

- `speed/` (RESULTS.md, LAYERS.md, detsim_kp.c, init3, qrun scripts, README) and `kernel/a4/`
  imported. KVM + patched 6.12.99 guest kernel + `mitigations=off pti=off`: full determinism
  stack **0.62× host native** (light stack 0.39×) vs ptrace 46.5–52.4× / seccomp 23.4–26.9×.
- `kernel/a4/src/detsim_eff.c` mask bit 4 now fmod_ret on `__x64_sys_time` (syscall
  boundary) instead of `ktime_get_real_seconds`. Verified in guest on egress-a with the
  A4 workload (full stack mask=13, scx=1, kernel RNG, `mitigations=off pti=off`):
  `EFF fmodret=__x64_sys_time btf=131229 ok`, 2/2 identical `TRACE n=96 hash=e85134530a09a6b8`.
  (Syscall body is skipped, so a non-NULL `time_t *` is not written — documented.)
- `qemu/kvm-deterministic-guest.sh` added as the KVM launch template (includes
  `mitigations=off pti=off nokaslr random.trust_cpu=off clocksource=tsc nowatchdog`).

## FLT-3 fix: net.delay advances the virtual clock (2027-01-01)

- `harness/src/detsim_ptrace.c`: removed the wall `usleep` for `net.delay`; each affected
  socket call now does `S->virt_ns += ms*1e6` and annotates the syscall line with
  `FAULT=net_delay advance_ns=<ns>`.
- `harness/tests/sanity.sh` 3c now asserts virtual advance, no wall sleep (200 ms/call run
  took 2 ms), and same-seed MATCH. Full harness sanity on egress-a: **17 passed, 0 failed**.
- `wb run --seedfile <net.delay 10@1>`: rep1/rep2 `MATCH events=21 hash=4d9e869e53a59c2e`,
  trace shows `9|sendto|... FAULT=net_delay advance_ns=10000000|5`.

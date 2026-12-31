# detsim A3 — kernel-side deterministic virtual RNG (linux-6.12.99)

Kernel patch that makes the kernel's own random numbers seed-derived for tasks in a
deterministic scope. No userspace buffer writes, no eBPF probe_write_user: the bytes hand-ed
out by `getrandom(2)`, `/dev/urandom`, `get_random_bytes()`, `get_random_u{8,16,32,64}()` are
generated inside the kernel from a per-task stream.

Everything ran on the boxd machine `egress-a` in `/home/boxd/detsimA` (the lane A patched
6.12.99 tree; vDSO/timekeeping patches already applied) and `/home/boxd/detsimA3`.

## Design (files patched by `src/apply_rng_patch.py`)

- `include/linux/sched.h`: adds opaque per-task state to `task_struct`:
  `detsim_rng_key`, `detsim_rng_ctr`, `detsim_rng_fork_seq`, `detsim_rng_active`.
- `drivers/char/random.c`:
  - boot params: `detsim_rng.seed=<dec|hex>` enables the subsystem and seeds
    `init_task` (`key = mix64(seed)`); `detsim_rng.scope=global|optin` (default `global`).
  - per-task stream: SplitMix64-style 64-bit generator keyed by `detsim_rng_key` and a
    per-task counter; byte stream is the little-endian encoding of successive 64-bit
    outputs.
  - `_get_random_bytes()` -> `get_random_bytes()`: deterministic path when task is in scope.
  - `get_random_bytes_user()`: new `detsim_rng_user_copy()` fills the user iov directly
    from the task stream (covers `getrandom(2)`, `/dev/urandom`, `/dev/random`).
  - `DEFINE_BATCHED_ENTROPY(get_random_u8/u16/u32/u64)`: in-scope tasks bypass the
    per-CPU ChaCha batch and return from the task stream (so calls are per-task, not
    per-CPU, and cannot leak state across tasks).
  - `detsim_rng_fork()`: called from `copy_process()` (kernel/fork.c) — child gets a
    derived key from `(parent_key, parent_fork_seq)` and inherits the active flag;
    the parent's own stream is not consumed.
  - `detsim_rng_enable_task()`: enable/disable scope on one task and give an opted-in
    root a seed-derived key when it had none.
- `fs/proc/base.c`: `/proc/<pid>/detsim_rng` (read `0|1`, write `1|0`; only same thread
  group may change it). The write toggles *scope membership* only — deterministic bytes
  are never written by userspace.

### Scope semantics

- **global** (`detsim_rng.seed=...`, default): every task (init, kernel threads, user
  processes) is in scope from boot; children derive their streams deterministically. This
  includes exec-time `AT_RANDOM` (the kernel uses `get_random_bytes` there), so stack
  canaries/auxv are also reproducible per boot.
- **optin** (`detsim_rng.scope=optin detsim_rng.seed=...`): no task is in scope unless a
  process writes `1` to `/proc/self/detsim_rng`; descendants inherit; writing `0` leaves
  scope. Unscoped tasks keep using the real CRNG (reproducibly *not* reproducible).
  Note the stream begins at enable time unless the task was already active during exec
  (an active `exec` consumes `AT_RANDOM` from the task stream).

## Measured results (raw logs in `logs/`, summary in `results.txt`)

Kernel `bzImage` sha256 `47a51fa5106f7a44767183f8c75a97f116d7cc71d5836de5c15e493928fa0154`,
QEMU `-m 2048 -smp 1 -enable-kvm -cpu host`, guest tests compiled with `~/ftlc`.

### Determinism

- **global**: 3 independent boots (`boot_g1..g3`) with seed `0xD37151A3` produce identical
  parent / forked-child / post-fork byte sequences (all 16-byte dumps equal, across boots).
  `boot_s2` with seed `0x12345678` produces a different sequence → seed controls the stream.
- **baseline** (no seed, true CRNG, `boot_base1..3`): all sequences differ per boot.
- **optin** (`boot_o1`, `boot_o2`, same seed): `unscoped-1` and `child-disabled` differ
  per boot (true RNG), while `scoped-1`, `scoped-2`, `child-inherited-1`, `parent-post`
  are identical across boots. `proc-state=1` after the write.

### Overhead (cycles/op, 100k–200k iterations; mean of 3 boots each)

| interface | baseline (no seed, CRNG) | detsim global | delta |
|---|---:|---:|---:|
| `getrandom(16)` syscall | 2090.7 | 1575.9 | **-24.6%** |
| `getrandom(1)` | 2071.9 | 1588.5 | -23.3% |
| `getrandom(32)` | 2198.8 | 1620.6 | -26.3% |
| `getrandom(64)` | 2470.2 | 1853.1 | -25.0% |
| `/dev/urandom` read(16) | 2486.4 | 1884.5 | -24.2% |
| kernel `get_random_u64` (module) | 154.4 | 64.7 | -58.1% |
| kernel `get_random_u32` (module) | 103.7 | 56.3 | -45.7% |
| kernel `get_random_bytes(16)` (module) | 665.0 | 63.6 | -90.4% |

The deterministic path is *cheaper* than the CRNG path (SplitMix64 per task vs ChaCha20
key erasure + per-CPU batching), so there is no positive overhead to pay. Unscoped tasks
in optin mode pay only an untaken branch: optin unscoped `getrandom(16)` = 2069–2215
cycles vs baseline 2037–2162. In-scope optin `getrandom(16)` = 1554–1584, matching global.

## Files

- `src/apply_rng_patch.py` — idempotent kernel patch script (all 5 files above).
- `src/t_detrng.c` — guest test/benchmark binary (`global`, `optin`, `bench [N] [scope]`),
  built with `~/ftlc -O2`.
- `src/detrng_bech.c` — kernel module benchmark for `get_random_u64/u32/bytes` (built with
  the kernel's own build system; modules are kernel build artifacts, not project code).
- `src/init` — initramfs init; runs the appropriate test+bench based on `/proc/cmdline`.
- `src/build_initrd_a3.sh` — builds initramfs and boots QEMU (`EXTRA=...` adds cmdline).
- `logs/boot_*.log` — full guest console logs; `results.txt` — parsed summary.

## Repro

```sh
# from this handoff directory, push sources to egress-a once:
for f in apply_rng_patch.py t_detrng.c detrng_bech.c init build_initrd_a3.sh; do
  boxd machine cp src/$f egress-a:/home/boxd/detsimA3/$f
done

# on egress-a:
cd /home/boxd/detsimA && python3 /home/boxd/detsimA3/apply_rng_patch.py
cd /home/boxd/detsimA/linux-6.12.99 && make -j8 bzImage        # ~4 min (sched.h touch)
cd /home/boxd/detsimA3
~/ftlc -O2 -o t_detrng t_detrng.c
mkdir -p mod && cp detrng_bech.c mod/ && echo 'obj-m += detrng_bech.o' > mod/Makefile
make -C /home/boxd/detsimA/linux-6.12.99 M=$PWD/mod modules
chmod +x init build_initrd_a3.sh

# baseline / global / optin / other seed:
bash build_initrd_a3.sh boot_base1.log
EXTRA="detsim_rng.seed=0xD37151A3" bash build_initrd_a3.sh boot_g1.log
EXTRA="detsim_rng.scope=optin detsim_rng.seed=0xD37151A3" bash build_initrd_a3.sh boot_o1.log
EXTRA="detsim_rng.seed=0x12345678" bash build_initrd_a3.sh boot_s2.log

# determinism check: same seed twice -> identical data lines
grep -aE '^(parent|child|scoped|unscoped|bench-first)' boot_g1.log > /tmp/g1.txt
grep -aE '^(parent|child|scoped|unscoped|bench-first)' boot_g2.log > /tmp/g2.txt
diff /tmp/g1.txt /tmp/g2.txt && echo IDENTICAL
```

## A4 integration (whole-guest determinism)

- A4 (`/home/boxd/detsimA4`) copied the lane A tree after this patch landed, so its tree
  already had `detsim_rng` compiled into `bzImage.patched2`. Rebuilt after fixing the
  early_param return value:
  `/home/boxd/detsimA4/bzImage.rng`
  (sha256 `3108cdef70c0462af47fb6ea6b7ccfe8e49a13153932889045d11fc48cbff00e`), built in
  the idle `detsimA4/linux` tree (vDSO/fmod_ret patches + detsim_rng).
- Integration cmdline: A4's `ds.seed=$2 ds.mask=13 ds.scx=1 detsim_rng.seed=$2`.
  Mask 13 = clock (bit 1) + fmod_ret time (bit 4) + timer effect (bit 8); eBPF getrandom
  bit 2 is dropped so all randomness comes from the kernel patch. RNG ablation = omit
  `detsim_rng.seed` (falls back to true CRNG).
- Measured (A4 workload, 4 threads x 24 iters, QEMU -m 1024 -smp 1 -enable-kvm -cpu host):
  - seed=1 (kernel RNG, mask=13): 100/100 runs `TRACE n=96 hash=0d91573572bd6147
    date=1700001000` (also 3/3 on the rebuilt bzImage.rng before the 100-run pass).
  - seed=2: 3/3 `TRACE n=96 hash=83362aeb5217d5be date=1700002000`.
  - no `detsim_rng.seed` control (mask=13): 4 runs -> 4 distinct hashes
    (cac1b7cc…, b1656d86…, cd499014…, f15c7f80…).
  - The eBPF-getrandom version (mask=15, A4's own run) gave hash f5b8531da5960292.

## Limits / notes

- `arch_get_random_long()/arch_get_random_seed_*()` (x86 RDRAND/RDSEED used by KASLR,
  stack canaries, arch code) are **not** intercepted; getrandom/`get_random_*` are.
  Boot with `nokaslr` and `random.trust_cpu=off` as before for full determinism.
- `get_random_u*` intercept is per-task, so kernel threads (in global scope) also draw
  from their own deterministic stream; in optin scope kernel threads stay true-random.
- The kernel tree already contained lane A's vDSO/timekeeping patches; `bzImage.laneA`
  (backup) is the pre-A3 kernel.
- The kernel itself is built with the kernel's normal toolchain (as in lane A); all our
  test/loader C code is FTLC-only.

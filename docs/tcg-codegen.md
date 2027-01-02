# TCG code generation: what it emits, what an optimiser could win, and what a new backend costs

Date 2027-01-02 · egress-a (x86-64, 8 vCPU) · QEMU **8.2.2** built from source
(`--target-list=x86_64-softmmu`) · guest `bzImage.612.crng` (6.12.99, detsim patches)
+ `initrd612.cpio.gz`, full-stack probe (`ds.seed=1 ds.mask=45 ds.scx=1 ds.ops=N
detsim_rng.seed=1`, `mitigations=off pti=off nokaslr`), TCG single-thread.

The question: TCG's output is simple, one-pass code; V8 runs an optimising compiler on
its generated code, so could a real optimiser (LLVM, GCC, FTLC, or a TCG-level pass)
make QEMU's translated blocks faster?

## 1. Baseline (the probe)

    qemu-system-x86_64 -m 1024 -smp 1 -kernel bzImage.612.crng -initrd initrd612.cpio.gz \
     -append "console=ttyS0 rdinit=/init panic=-1 quiet mitigations=off pti=off nokaslr \
              random.trust_cpu=off clocksource=tsc nowatchdog ds.seed=1 ds.mask=45 \
              ds.scx=1 ds.ops=2000 detsim_rng.seed=1" \
     -nographic -no-reboot -accel tcg,thread=single -icount shift=0,sleep=off,align=off \
     -cpu max,-rdrand,-rdseed -rtc base=2000-01-01

- **wall 14.78 / 14.72 / 14.82 s** for `ds.ops=2000`; `RESULT checksum=e6b726ed3daf9c7a`
  on every run (5/5 later in the interleaved A/B, §4).
- `-icount shift=8,sleep=off,align=off` (the downstream replay settings) does **not**
  boot this guest: with `-smp 1` and this cmdline the boot log fills with
  `rcu_preempt detected stalls ... rcu_preempt kthread starved` and init is never
  reached within 300 s. Shift=8 charges 256 ns of virtual time per executed guest
  instruction and starves the single vCPU. The TCG scripts in this repo
  (`qemu/b2/README.md`, and the speed-lane TCG runs) use **`shift=0`**, which is the
  value used for everything below. (`b2/README.md`: `shift=10` is ~20x slower than
  `shift=0`.)

## 2. What TCG emits (hot TB dump)

TB frequency from `-d nochain,exec -dfilter 0x400000+0x6000` (ops=200): 460 unique TBs
in the guest target binary, 185,840 TB executions; the top TBs are the formatting
loop at `0x401f41` (41,544), `0x401f30` (41,543), `0x402017` (34,671), ...

`-d in_asm,op,out_asm -dfilter 0x401f00+0x200` gives the hot block:

    IN: 0x401f41:  45 39 c8 0f 85 cd 00 00 00   (cmp %r8d,%r9d ; jne ...)

    OP (after tcg_optimize + liveness), 22 ops:
      ld_i32 temp, env, -16              icount prologue
      add_i32 temp, temp, -2
      brcond_i32 temp, 0, lt, L0
      st16_i32 temp, env, -16
      st8_i32 0, env, -12                can_do_io = 0
      mov_i64 cc_src, r9                 lazy flags: materialise cc_src/cc_dst
      sub_i64 cc_dst, r8, r9
      ext32u_i64 tmp, cc_dst             zero-extend for a 64-bit compare
      mov_i32 cc_op, 0x10                cc_op = CC_OP_SUBL
      brcond_i64 tmp, 0, ne, L1
      add_i64 rip, rip, 9; goto_tb 1; exit_tb ...        (taken)
      add_i64 rip, rip, 0xd6; call lookup_tb_ptr; goto_ptr (not taken)
      exit_tb ...                        (L0)

    OUT: [size=160] — 34 host instructions for the whole TB; 16 on the hot path
      (8 of them the icount prologue: load, add, test, jl, store16, store8 ...),
      6 for flag state (2 env loads, sub, 2 env stores, store cc_op),
      `mov %r12d,%ebx` + `test %rbx,%rbx` + `jne`, and the exit path.

The hot block `0x401f30` (`movzbl (%rdi),%r8d; movzbl (%rsi),%r9d; test %r8d,%r8d;
je ...`, 4 guest instructions) is **320 bytes / 45 host instructions**; each of its
two softmmu loads (`qemu_ld_a64_i64`) is a 10-instruction TLB fast path
(load tlb entry, shr/and/add, compare page, branch to slow path, load addend, byte
load) and the second load reloads the same `-0x100(%rbp)` / `-0xf8(%rbp)` constants.

So: **2 guest instructions -> 34 host instructions**, 4 guest instructions with two
memory operands -> 45 host instructions. TCG's one-pass emitter does no scheduling,
no cross-op optimisation, and keeps guest registers/flag state in the `env` struct.

## 3. The waste a modern optimiser would remove

1. **Lazy-flag materialisation**: `cc_src` / `cc_dst` / `cc_op` are written to the
   CPU state for every flag-producing guest instruction, even when the only consumer
   in the TB is the following branch and the next TB will overwrite them
   (6 host instructions in the 0x401f41 TB: 2 loads, sub, 2 stores, cc_op store).
2. **Zero-extend + 64-bit compare instead of a 32-bit compare**:
   `ext32u_i64 tmp, cc_dst; brcond_i64 tmp, $0, ne` emits `mov %r12d,%ebx;
   test %rbx,%rbx; jne` where `test %r12d,%r12d; jne` suffices.
3. **Repeated address arithmetic / constant reloads**: the softmmu fast path reloads
   `tlb_mask` and `tlb_addend` from `env` for every load in a TB; both loads in
   0x401f30 reload the same two env fields.
4. **Per-op loads/stores of guest state** (r8, r9 are `env` fields): TCG's allocator
   only keeps a temp in a register within its own live range, so a value used in two
   ops is fetched twice unless it is the same temp.
5. **The icount prologue** in every TB: 5 TCG ops / 8 host instructions
   (`load icount_decr; add -icount; test; jl exit; store u16; store can_do_io=0`).
   Under `-icount shift=0` this is ~20% of the hot TB's instructions and cannot be
   removed without changing icount semantics.
6. **Exit bookkeeping**: `add_i64 rip, rip, K` plus the store back to env on every
   exit (6 host instructions).
7. **TB chaining is already direct**: `goto_tb` patched jumps are used
   (`qemu/b2/README.md` measured `-d nochain` costs 2.2-2.6x); the
   `lookup_tb_ptr` indirect path only runs when the chain slot is not linked yet.

## 4. Prototype: a TCG op-list peephole pass (route b)

Implemented `tcg_peephole_fold()` in `tcg/tcg.c` (8.2.2), called from
`tcg_gen_code()` right after `tcg_optimize()`. It folds

    ext32u_i64 tmp, src ; brcond_i64 tmp, $0, {EQ,NE}, L
    ->  brcond_i32 src, $0, {EQ,NE}, L

and removes the `ext32u` op when the branch was its only use (verifies use count
first). On the hot TB the `op_opt` dump afterwards shows `brcond_i32 cc_dst,$0x0,ne`
and the emitted `mov %r12d,%ebx` is gone (OUT 160 -> 156 bytes); checksum unchanged.

Interleaved A/B, 5 pairs, `ds.ops=2000` each, same checksum
`e6b726ed3daf9c7a` in all 10 runs:

| arm | wall (s) | mean |
|---|---|---|
| base QEMU 8.2.2 | 14.85, 14.66, 14.62, 14.62, 14.56 | 14.66 |
| + peephole pass | 14.58, 14.65, 14.59, 14.90, 15.31 | 14.81 |

**No measurable wall-time change** (differences are inside the +-2-5% run-to-run
drift). The pass fires on compare+branch TBs and saves 1 host instruction per firing,
which is ~0.2% of the dynamic instruction count at best. This is the honest answer to
"can a peephole fix TCG": no — the waste is structural (flag state machine, env
materialisation, TLB fast path, instruction selection), not a few redundant ops.

## 5. What a real optimising backend would take

* LLVM on the TCG op list (or on emitted C), measured on the same TB corpus:
  clang 18 `-O2` costs **43 ms/TB** per process and **2.13 ms/TB** batched
  (1,288 TBs in one TU), against **5.0 us/TB** for TCG's own emitter
  (`tcg_gen_code`: mean 5.03 us, median 3.81 us, 128 ns/op; measured 2027-01-02).
  Compiling every TB with LLVM would be ~400x the compile cost — for a boot with
  10^4-10^5 TBs that is tens to hundreds of seconds. Viable only as a
  **hot-TB recompiler** (profile, then recompile the top TBs) or a **trace/superblock
  compiler** over chained TBs.
* The real wins require cross-TB dataflow: flag liveness across a chained TB boundary
  (drop dead `cc_*` stores, drop the `ext32u`), constant/address CSE across the
  TLB fast paths, keeping guest registers in host registers across a trace. That is
  a TCG-IR-level optimizer pass or a trace JIT, not an off-the-shelf backend on a
  single TB.
* Scope estimate: 4-8 weeks for an LLVM-based per-TB backend (TCG op -> LLVM IR,
  QEMU helper ABI, softmmu TLB fast-path translation, exit/chaining contract,
  compile cache, fallback to the built-in emitter) plus 1-2 weeks for the trace /
  flag-liveness layer. A custom TCG-level peephole+dataflow pass that stays inside
  TCG (no LLVM) is a 1-2 week prototype with less upside.

## 6. Could FTLC be that backend?

Same-day measurements (FTLC 0.6.1 x64-linux; 1,288 TB functions generated from the
`-d op` dump of the same workload, ~34 statements each):

| arm | per TB | vs TCG emitter (5.0 us) |
|---|---:|---:|
| TCG own emitter | 5.0 us | 1x |
| FTLC, thin C per TB, batch `-O3 -j1` | 159 us | 32x |
| FTLC, same batch `-O3` 8 threads | 104 us | 21x |
| FTLC, same batch `-O0 -j1` | 80 us | 16x |
| FTLC, one process per TB | 3.9 ms | 780x |
| LLVM (clang 18 `-O2`), batch | 2.13 ms | 423x |

- FTLC's own `--time` split on the batch (`-O3 -j1`): lex 21 us, parse+sema 46 us,
  lower 18 us, optimize+codegen 40 us per TB — 95% before codegen. Even a
  hypothetical IR-direct in-process FTLC (skip the C front end, lower+opt+codegen
  only, ~58 us/TB) is ~12x TCG's emitter.
- Structural blockers, not just speed: FTLC is a whole-program static-executable CLI
  compiler (no library/JIT API, no public IR builder; `-shared` refused in 0.6.1;
  `-c` objects are source text), and TCG needs patchable code in its own W^X buffer
  (`goto_tb` chain slots), a pinned `env` register, QEMU's helper ABI and the
  inline softmmu TLB path. Emitting C per TB and spawning ftlc per TB is 780x too
  slow and cannot feed the code cache.

**Verdict**: FTLC cannot be TCG's backend today; its strength (whole-program compile
speed) does not carry to per-TB JIT. The cheapest credible step is a TCG-level
optimizer/trace pass (flag liveness first), with LLVM (or a custom backend) reserved
for hot TBs after profiling.

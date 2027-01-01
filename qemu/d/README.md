# lane D — SMP QEMU record/replay (8.2.2)

QEMU 8.2.2 upstream refuses record/replay with more than one vCPU
(`replay_add_blocker("smp")`). This patch series lifts that block and makes
`-smp 2` record → replay reproduce the record hash exactly, so the TCG RR
scheduler, the icount slice budget and the virtual-APIC interrupt path behave
identically in RECORD and PLAY.

Patch: [`qemu-8.2.2-detsim-d-smp-replay.patch`](qemu-8.2.2-detsim-d-smp-replay.patch)
(8 files, 143 added lines, built and verified on QEMU 8.2.2 + Alpine `vmlinuz-virt`).

## What the patch does

1. `system/vl.c` — drop the `smp` replay blocker.
2. `replay/replay-internal.h`, `replay/replay.c`, `include/exec/replay-core.h` —
   new `EVENT_SWITCH_CPU` replay event plus `replay_switch_cpu()` /
   `replay_has_switch_cpu()`; the RR scheduler logs which vCPU gets the slice
   and PLAY consumes the same switch from the log.
3. `accel/tcg/tcg-accel-ops-rr.c` —
   - the icount timer/account block no longer wipes the recorded switch: the
     recorded vCPU switch is consumed *before* `icount_handle_deadline()` sets the
     budget (`rr_next_cpu` / `rr_last_cpu` track the RR position, reset on guest
     reset);
   - the icount kick timer is not stopped while the vCPUs are idle under icount
     (it used to drop the kick that ends a slice);
   - in PLAY, every recorded switch event is consumed at the top of the loop
     (`while (replay_has_switch_cpu())`), not only when `cpu != rr_last_cpu`:
     after an empty slice (`exit_request` from an icount kick) or a virtual-clock
     checkpoint, the next recorded event could be an `EVENT_SWITCH_CPU` while
     `cpu` already equalled `rr_last_cpu`, which stalled replay at
     `replay_get_instructions() == 0`;
   - the post-exec `cpu = CPU_NEXT(cpu)` is replaced by an explicit per-mode
     step: NONE/RECORD advance round-robin, PLAY re-synchronises with the log;
   - a guard prints `REPLAY DIVERGED: no icount progress at <n>` and exits
     instead of spinning forever if the log and the replay ever disagree.
4. `accel/tcg/tcg-accel-ops-icount.c` — in PLAY the full icount budget goes to
   the running vCPU (`icount_percpu_budget()` returns `limit`), matching how the
   RECORD run actually spent its slices.
5. `accel/tcg/cpu-exec.c` — `CPU_INTERRUPT_POLL` (the virtual-APIC event that
   `need_replay_interrupt()` never records) is serviced in PLAY even when no
   replay interrupt is pending. Without this it stayed latched and was delivered
   ahead of a recorded interrupt, swallowing that event (replay took a #GP the
   record never did).
6. `target/i386/helper.c` — `do_cpu_init()` keeps `neg.icount_decr` and
   `icount_extra` across `cpu_reset()`. `cpu_reset()` zeroes the decrementer, so
   an INIT delivered mid-slice made `icount_get_executed()` count the whole
   unused budget as executed and wrote a bogus INSTR event into the log; the
   replay then executed those instructions on the freshly reset AP and faulted.

No APIC pending state (IRR/ISR) is serialised: the vAPIC state is rebuilt by
deterministic re-execution, and `vmstate_apic_common` still covers snapshots.
A 10× longer SMP probe (see below) reproduced the record hash bit-for-bit with
no APIC state handling, so the "pending APIC interrupts drift the replay" report
did not reproduce on this workload.

## Measured

Guest: Alpine `vmlinuz-virt`, `-smp 2 -m 512 -machine pc -accel tcg,thread=single
-icount shift=8,sleep=off,align=off`, probe = static Go `/init` (4 goroutines,
`time.Sleep` every step, SHA-256 over each step, `H=` on the serial console).

| run | record | replay |
| --- | --- | --- |
| `-smp 2`, `smp_probe.go` (`initramfs.cpio.gz`) | `a3ed7cd3c75c02b045d08d08c21f298e84261fd6cc388f42d8327c251f360448` | 3/3 identical, rc=0, same `first_switches` |
| `-smp 1` (regression) | `9f128ab3369101c8cba69cf93908538632b6a09e851660e50b9daa86178665fe` | identical, rc=0 |
| `-smp 2`, 10× probe (`N=200000`, sleeps every 10%) | `8bc6c943ed4bf8e15337939189d9d785fd6bbcb0c78efb279da49ebe1369c955` | identical, rc=0 |

The table rows are from a build of exactly the patch above (debug prints removed);
the same patch was rebuilt with `ninja -j8` and re-measured.

## Apply and build

```sh
tar xf qemu-8.2.2.tar.xz && cd qemu-8.2.2
patch -p1 < .../qemu-8.2.2-detsim-d-smp-replay.patch
./configure --target-list=x86_64-softmmu --disable-werror
ninja -C build
```

Then `run_smp_replay.sh` (in this folder; expects `vmlinuz-virt`,
`initramfs.cpio.gz` and `smp_probe.go` built as `/init` next to it) records
once and replays 3 times, printing `H=` and the first vCPU switch icounts.

## Caveats

- Still TCG single-thread (`-accel tcg,thread=single`) + `-icount`; the patch
  lifts the vCPU-count block only.
- Round-robin scheduling is only as deterministic as the recorded kick timer;
  workloads that keep the host I/O thread busy between slices may still need a
  longer kick period (`TCG_KICK_PERIOD`).
- Replay can only consume exactly what the record wrote: a divergent run aborts
  with `REPLAY DIVERGED` instead of hanging.

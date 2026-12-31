# QEMU snapshot + time travel (single-vCPU, patched QEMU 8.2.2)

Status: **works** — measured on egress-b with a self-built QEMU 8.2.2 + the two patches
in `b/qemu-8.2.2-detsim-b.patch`. Record a deterministic run, stop it mid-way, `savevm`,
continue to get `H0`, then `loadvm` and continue twice more to get `H1` and `H2`:
`H_record == H0 == H1 == H2` (`74b13db4c8bb98…`), reproduced twice.

Stock QEMU 8.2.2 refuses this: `replay_can_snapshot()` returns
`replay_mode == REPLAY_MODE_NONE || !replay_has_events()`, and the async event queue is
always non-empty during an icount+blkreplay run, so `savevm` fails with
`Error: Record/replay does not allow making snapshot right now. Try once more later.`
(60 retry attempts in replay, 20 in record — all refused).

## The two patches (`b/qemu-8.2.2-detsim-b.patch`)

1. **`replay/replay-snapshot.c`** — in `REPLAY_MODE_PLAY`, `replay_can_snapshot()` returns
   `true`. The replay position is already part of the replay vmstate (`file_offset`,
   `current_icount`, `instruction_count`, `data_kind`, `has_unread_data`, …):
   `replay_pre_save` records `ftell(replay_file)`, `replay_post_load` re-seeks and
   re-fetches the next event. A snapshot is therefore **state + pending effect position**.
2. **`hw/i386/kvmvapic.c`** — `vapic_enable_tpr_reporting()` returns early when
   `replay_mode != REPLAY_MODE_NONE`. Without this, QMP `loadvm` deadlocks: the main thread
   (`loadvm` → `vapic_post_load` → `vapic_enable_tpr_reporting` → `run_on_cpu`) waits on
   `qemu_work_cond` while the vCPU thread (`rr_cpu_thread_fn`) blocks in
   `replay_mutex_lock()`. TCG never uses the KVM vapic TPR reporting anyway.

## Build QEMU 8.2.2 with the patches

```sh
curl -fsSLO https://download.qemu.org/qemu-8.2.2.tar.xz
tar xf qemu-8.2.2.tar.xz && cd qemu-8.2.2
patch -p1 < /path/to/world-balance/qemu/b/qemu-8.2.2-detsim-b.patch
./configure --target-list=x86_64-softmmu --disable-docs --disable-tools \
            --enable-debug --disable-werror
ninja -C build -j8          # ~4 min on 8 cores
build/qemu-system-x86_64 --version   # QEMU emulator version 8.2.2
```

## Use: record, then replay with `savevm` / `loadvm` branching

Common environment (from `qemu/b2/README.md`: the deterministic config):

```sh
QEMU=~/qemu-8.2.2/build/qemu-system-x86_64
COMMON="-machine pc -accel tcg,thread=single -smp 1 -m 512 -display none -no-reboot
  -nodefaults -monitor none -rtc base=2000-01-01T00:00:00
  -kernel vmlinuz-virt -initrd initramfs.cpio.gz -cpu qemu64,-rdrand,-rdseed -net none
  -append 'console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog'
  -drive file=disk3.qcow2,if=none,id=rr
  -qmp unix:/tmp/qmp.sock,server=on,wait=off"
```

A block device is required to hold the vmstate (an orphan qcow2 is enough:
`qemu-img create -f qcow2 disk3.qcow2 64M`; without one QEMU says `no block device can
store vmstate for snapshot`). Record/replay also needs `-icount shift=10,sleep=off,align=off`
(the `shift=0` config works too; the B report measured `shift=10` here).

```sh
# 1) record
$QEMU $COMMON -icount shift=10,sleep=off,align=off,rr=record,rrfile=r3.log,rrsnapshot=init \
      -serial file:rec.log
# guest prints PROBE_START ... H=<hash>; stop the VM when done

# 2) replay with -S (paused), then drive with QMP (see b/exp3h.py for the full driver):
#    cont
#    wait for PROBE_START, sleep a bit
#    stop                  (required before savevm/loadvm)
#    savevm s1             (human-monitor-command)  -> succeeds on attempt 0
#    cont -> guest prints H0, exit
#    stop
#    loadvm s1  -> ok
#    cont -> guest prints H1
#    stop -> loadvm s1 -> cont -> guest prints H2
$QEMU $COMMON -S -icount shift=10,sleep=off,align=off,rr=replay,rrfile=r3.log,rrsnapshot=init \
      -serial file:rep.log
```

QMP commands used:

```json
{"execute":"qmp_capabilities"}
{"execute":"cont"}
{"execute":"stop"}
{"execute":"human-monitor-command","arguments":{"command-line":"savevm s1"}}
{"execute":"human-monitor-command","arguments":{"command-line":"loadvm s1"}}
{"execute":"cont"}
```

`qemu/b/exp3h.py` is the working driver (it uses `QEMU_BIN`, `-drive file=disk3.qcow2,...`,
`-icount shift=10,sleep=off,align=off,rr=...` and asserts H equality).

## Measured result (egress-b, 2026-12-31)

```
RECORD H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
SAVEVM OK attempt 0 ''
BRANCH0 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
LOADVM: (ok)
BRANCH1 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
LOADVM2: (ok)
BRANCH2 H=74b13db4c8bb98178941b8ab8f5a905f76c308a974bea206b30f2e04183cde34
VERDICT record==b0==b1==b2: True
```

(Two runs, identical hash. Reproduced on QEMU 8.2.2 built from source on egress-b.)

## Caveats (honest)

- **Single vCPU only.** QEMU record/replay refuses `smp>1`
  (`Record/replay feature is not supported for 'smp'`); `-accel tcg,thread=multi` with
  icount is refused (`No MTTCG when icount is enabled`).
- **Needs the patched QEMU 8.2.2** (stock 8.2.2 refuses every snapshot mid-run).
- **`loadvm` must be sent after QMP `stop`** (pending vCPU work cannot complete while the
  vCPU is running under replay).
- The snapshot is a VM-state + replay-position pair, not a memory-COW tree: rolling back
  re-executes from the saved replay offset. There is no snapshot tree/branch manager yet
  (one snapshot at a time is what the experiment exercised; branching twice from `s1`
  worked).
- Determinism depends on the deterministic config (`qemu/README.md`): fixed RTC,
  `clocksource=tsc`, `nokaslr`, `random.trust_cpu=off`, cpu without rdrand/rdseed,
  `-icount shift=0|10,sleep=off,align=off`, `-nodefaults`, single thread.

## Finding it from `wb doctor`

`wb doctor` prints a QEMU line (`qemu-system-x86_64` version; set `WB_QEMU=/path/to/qemu`
to point at the patched build). It is informational (non-fatal) — the userspace harness does
not need QEMU. A patched build is recognised by its `8.2.2` version plus the source patch
being applied; if `savevm` still says `Record/replay does not allow making snapshot right
now`, you are on the unpatched binary.

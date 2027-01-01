# QEMU device determinism (lane B3, QEMU 8.2.2 on egress-b)

What each device face needs to be deterministic, measured 2026-12-31 on QEMU 8.2.2
(Ubuntu 24.04), Alpine `linux-virt 6.6.142` + busybox initramfs, two-run consistency plus
record → replay×2 for the faces that need replay. Full command set, guest scripts and 31
raw serial logs: [`b3/README.md`](b3/README.md), `b3/src/`, `b3/logs/`.

| device face | deterministic with icount alone? | replay needs | works with `-icount shift=10,sleep=off` + `rr=record`? |
|---|---|---|---|
| **timers** (TSC / HPET / acpi_pm, RDTSC, clock_gettime) | **yes** — 2/2 identical for all 3 clocksources (no-icount 0/2) | no record needed for rerun; `rr=record` replays 3/3 identical | yes |
| **block** (IDE `ide-hd`) | content yes, printk timestamps drift ±0.5 s without rr | **`blkreplay`** wrapper + `rr=record` | **no** — ATA probe times out under record (SRST failed, no sda) |
| **network** (virtio-net, user netdev) | no (slirp-driven) | **`filter-replay`** on the netdev is mandatory; replay without it dies (`Missing character write event in the replay log`) | **no** — record silently drops all replies (ping 0/3, 0 bytes) |
| **serial input** (ttyS0) | no | automatic in rr (no filter needed) | **no** — record receives 0 bytes |
| **PS/2 keyboard** (evdev) | no | automatic in rr (no filter needed) | **no** — record receives 0 events |

## The key trap: `sleep=off` + `rr=record` silently drops external input

With `-icount shift=10,sleep=off` during `rr=record`, the vCPU's virtual clock jumps past
timers as soon as it is idle and the main loop is starved of the replay mutex, so
asynchronous external input (net packets from slirp, chardev reads, key events) is queued
by the replay layer and never delivered before the guest times out. One root cause, three
symptoms (network 0/3, serial 0 bytes, keyboard 0 events); block/ATA probing fails in
record mode for the same reason.

**Rule: do not use `sleep=off` together with `rr=record` if any external input device is in
play.** Use `-icount shift=auto` (the QEMU-doc form) or `sleep=on`.

- `shift=auto` (record + replay) gave byte-identical serial logs (including kernel
  timestamps) for net / serial / kbd / block.
- Timers work with either setting (and with `sleep=off`, no rr).
- Measured example: with `shift=10,sleep=on` record works (`n3_rec.log` ping=6ce7eae7…;
  `kbd=de4d2a7d…`).

## Per-face commands (short form; full form in `b3/README.md`)

Timers:

```sh
qrun.sh timers t1.log 60 -icount shift=10,sleep=off,align=off
APPEND_EXTRA=clocksource=hpet qrun.sh timers t_hpet_1.log 60 -icount shift=10,sleep=off,align=off
qrun.sh timers t_rr_rec.log 60 -icount shift=10,sleep=off,align=off,rr=record,rrfile=t.rr
qrun.sh timers t_rr_rep1.log 60 -icount shift=10,sleep=off,align=off,rr=replay,rrfile=t.rr
```

Block (blkreplay wrapper):

```sh
DI="-drive file=iimg.qcow2,if=none,id=img-direct \
    -drive driver=blkreplay,if=none,image=img-direct,id=img-blkreplay \
    -device ide-hd,drive=img-blkreplay"
qrun.sh block b3_rec.log 90 $DI -icount shift=auto,rr=record,rrfile=b3.rr
qemu-img create -f qcow2 iimg.qcow2 16M        # reset before each replay
qrun.sh block b3_rep1.log 90 $DI -icount shift=auto,rr=replay,rrfile=b3.rr
```

Network (`filter-replay` is mandatory):

```sh
NET="-netdev user,id=n1 -device virtio-net-pci,netdev=n1 -object filter-replay,id=rep,netdev=n1"
qrun.sh net n_rec.log 120 $NET -icount shift=auto,rr=record,rrfile=n.rr -serial file:n_rec.log
qrun.sh net n_rep1.log 120 $NET -icount shift=auto,rr=replay,rrfile=n.rr -serial file:n_rep1.log
```

Serial input / keyboard: automatic under rr — use the socket chardev + `serq.cpp` or QMP
`sendkey` driver in `b3/src/` with `shift=auto`.

## QEMU refuses outright

- `-rtc base=localtime` with record/replay: `Record/replay feature is not supported for
  '-rtc base=localtime'` (use `-rtc base=2000-01-01T00:00:00`).
- `-smp > 1`, `-accel tcg,thread=multi` (with icount), `-snapshot` are replay blockers in
  mainline (`replay_add_blocker` in `system/vl.c`).

## Measured consistency (egress-b, 2026-12-31)

- timers: icount 2/2 identical (`H=1841d010…`), HPET 2/2 (`d162772a…`), acpi_pm 2/2
  (`8cba3ad0…`); no-icount 0/2; record + 2 replays identical (`a297e287…`).
- block: record and 2 replays byte-identical full logs (incl. block 3.037 s timestamps).
- net: record + 2 replays byte-identical (`ping=6ce7eae7…`, incl. time= values and kernel
  timestamps).
- serial: record + 2 replays identical (`nbytes=17 serial_in=a1dc59c5…`).
- keyboard: record + 2 replays identical (`kbd=dad8c35d…`).

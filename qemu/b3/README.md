# detsim B3 — QEMU device determinism (egress-b)

QEMU 8.2.2 (Debian, Ubuntu 24.04), host egress-b (AMD EPYC KVM guest), guest Alpine
`linux-virt 6.6.142-0-virt` + 9.5 MB busybox initramfs (single `/init`, no udev).
All arms are **two-run consistency (same seed / same event stream)** plus a
record → replay×2 arm for the device faces that need replay.

Guest workload = a 20-line `/bin/sh` script (`src/init.sh`) selecting a mode on the
kernel command line: `mode=timers|block|net|serial|kbd`.  `timers` runs the existing
Go probe binary (`~/detsim-b/probe.go`, clocks + rdtsc + getrandom + 4-thread mix).

## TL;DR — what each device face needs

| face | deterministic with icount alone? | replay needs | works with `-icount shift=10,sleep=off`? |
|---|---|---|---|
| timers (TSC / HPET / acpi_pm, RDTSC, clock_gettime) | **yes** (2/2 identical for all 3 clocksources; no-icount 0/2) | no `-record` needed for rerun; `rr=record` replays 3/3 identical | yes |
| block (IDE `ide-hd` + `blkreplay`) | content yes, boot log timestamps drift ±0.5 s without rr | `blkreplay` wrapper + `rr=record` | **no** — ATA probe times out under record (SRST failed, no sda) |
| network (virtio-net + `filter-replay` + user netdev) | no (slirp-driven) | `filter-replay` on the netdev is **mandatory**; replay without it dies: `Missing character write event in the replay log` | **no** — record silently drops all replies (ping 0/3, 0 bytes) |
| serial input (ttyS0) | no | automatic in rr (no filter needed) | **no** — record receives 0 bytes |
| PS/2 keyboard (evdev) | no | automatic in rr (no filter needed) | **no** — record receives 0 events |

**Root cause of the `sleep=off` failures** (one class, three symptoms): with
`-icount shift=10,sleep=off`, during `rr=record` the vCPU's virtual clock jumps past
timers as soon as it is idle and the main loop is starved of the replay mutex, so
asynchronous external input (net packets from slirp, chardev reads, key events) is
queued by the replay layer and never delivered before the guest times out.  With
`-icount shift=10,sleep=on` (or `shift=auto`, the QEMU-doc form) all three work and
replay identically.  Block/ATA probing fails in record mode for the same reason.

**Do not use `sleep=off` together with `rr=record`** if any external input device is
in play.  `shift=auto` (record+replay) gave byte-identical serial logs (including
kernel timestamps) for net / serial / kbd / block.  Timers work with either.

Measured, egress-b, 2026-12-31.

## 1. Timers

Probe prints `H=<sha256>` over 4 worker hashes + mono/real/rdtsc/getrandom readings.

```
# icount shift=10,sleep=off,align=off  → 2 runs identical
H=1841d0104f9546dd3e0ad271c822a7d77517d72763f1cdff155db10571db61e5   (t1.log, t2.log)
# no icount (plain tcg,thread=single) → 2 runs differ
2350a5c5… vs fcf3cf48…                                               (t_noic_1/2.log)
# clocksource=hpet  (icount) → 2 runs identical  d162772a…           (t_hpet_1/2.log)
# clocksource=acpi_pm (icount) → 2 runs identical  8cba3ad0…         (t_pm_1/2.log)
# rr=record + 2 replays → identical, and equal to record
a297e287… ×3                                                         (t_rr_rec/rep1/rep2.log)
```

`-rtc base=localtime` + `rr=record` is **refused** by QEMU:
`Record/replay feature is not supported for '-rtc base=localtime'` (rc 1).  (also
known: `-snapshot`, `-smp > 1`, `-accel tcg,thread=multi` are rejected by rr in
mainline.)

Commands (run from `~/detsim-b3` on egress-b):
```
# icount runs
qrun.sh timers t1.log 60 -icount shift=10,sleep=off,align=off
# no icount
qrun.sh timers t_noic_1.log 60
# hpet
APPEND_EXTRA=clocksource=hpet qrun.sh timers t_hpet_1.log 60 -icount shift=10,sleep=off,align=off
# record/replay
qrun.sh timers t_rr_rec.log 60 -icount shift=10,sleep=off,align=off,rr=record,rrfile=t.rr
qrun.sh timers t_rr_rep1.log 60 -icount shift=10,sleep=off,align=off,rr=replay,rrfile=t.rr
```

## 2. Block — `blkreplay` + `ide-hd`

Guest writes 64 KiB of zeros to `/dev/sda` (16×4K), writes a 35-byte pattern at
sector 3, `sync`, then reads blocks 0,1,2,3,7,15,3 and prints their sha256[0:16].

`-icount shift=auto,rr=…` (device `ide-hd` through `blkreplay`):

```
b3_rec.log   ad7facb2… ×3 0f17bd5b… ad7facb2… ×2 0f17bd5b…   (record)
b3_rep1.log  same — full serial log from INIT mode identical to record
b3_rep2.log  same — identical
```
`diff <(sed -n '/INIT mode/,$p' b3_rec.log) <(… b3_rep1.log)` → identical (block 3.037 s
timestamps included).

icount-only (shift=10,sleep=off), 2 runs: same 7 hashes (`bi1.log`/`bi2.log`), but
`[1075.88]` vs `[1075.30]` printk timestamps for the same events differ (async block
completion time leaks into virtual time without rr).  So content is deterministic,
timestamps are not — use rr for byte-identical logs.

Control without `blkreplay` (direct `ide-hd,drive=img-direct`, rr record/replay):
on this simple synchronous wr/read workload it still replayed identically
(`z_rec.log`, `z_rep.log`) — QEMU does not refuse a non-wrapped drive, so the
`blkreplay` requirement is a docs/ordering requirement, not enforced; for anything
with real async completion it is what records completion order.

Commands:
```
qemu-img create -f qcow2 iimg.qcow2 16M
DI="-drive file=iimg.qcow2,if=none,id=img-direct \
    -drive driver=blkreplay,if=none,image=img-direct,id=img-blkreplay \
    -device ide-hd,drive=img-blkreplay"
qrun.sh block b3_rec.log 90 $DI -icount shift=auto,rr=record,rrfile=b3.rr
qemu-img create -f qcow2 iimg.qcow2 16M   # reset before each replay
qrun.sh block b3_rep1.log 90 $DI -icount shift=auto,rr=replay,rrfile=b3.rr
```

## 3. Network — `virtio-net` + `user` netdev + `filter-replay`

Guest: static 10.0.2.15/24, gw 10.0.2.2; `ping -c3 -W10 10.0.2.2`; hash the 3
`seq=` lines (strips time=).  `-icount shift=auto` (QEMU-doc form):

```
n_rec.log   ping=6ce7eae7…   seq 0,1,2  time=0.336/81.963/51.749 ms
n_rep1.log  identical to record (full log, incl. ping times and kernel timestamps)
n_rep2.log  identical
```

With `shift=10,sleep=off` + `rr=record` + filter-replay: ping gets **0/3 replies**
(`n_rec` earlier run; filter-replay queues inbound packets as REPLAY_ASYNC_EVENT_NET
and they are never delivered while sleep=off jumps the clock).  With `shift=10,sleep=on`
record works (`n3_rec.log`, ping=6ce7eae7…).

Without `filter-replay`, record works (packets pass through, `n2_rec`) but replaying
that log dies: `qemu-system-x86_64: Missing character write event in the replay log`
(`n2_rep.log`).  filter-replay is mandatory for net replay.

Command:
```
NET="-netdev user,id=n1 -device virtio-net-pci,netdev=n1 -object filter-replay,id=rep,netdev=n1"
qrun.sh net n_rec.log 120 $NET -icount shift=auto,rr=record,rrfile=n.rr -serial file:n_rec.log
qrun.sh net n_rep1.log 120 $NET -icount shift=auto,rr=replay,rrfile=n.rr -serial file:n_rep1.log
```

## 4. Serial input (ttyS0) — automatic in rr, no filter

Host side: QEMU `-chardev socket,id=c0,host=127.0.0.1,port=NNN,server=on,wait=off
-serial chardev:c0`; `serq.py` connects, waits for guest `stty -F /dev/ttyS0 raw`
(`stty_ok`), sends `ABCDEFGHIJKLMNOPQRST`.  Guest `dd if=/dev/ttyS0 bs=1 count=20`,
hashes the bytes.

```
s_rec.log   nbytes=17 serial_in=a1dc59c5…   (shift=auto, rr=record)
s_rep1.log  identical (no input sent; replay injects recorded chars)
s_rep2.log  identical; full log incl [20.938929] timestamps identical
```
With `shift=10,sleep=off` + rr=record: `nbytes=0` (input never reaches the guest).
With plain icount (no rr) the same input yields `nbytes=20 serial_in=4080c4dc…` — serial
input is inherently nondeterministic without record, which is why rr records it.

Commands: `python3 serq.py s_rec.log ABCDEFGHIJKLMNOPQRST 60 -icount shift=auto,rr=record,rrfile=s.rr`
then replay with `""` as input and `rr=replay`.

## 5. Keyboard (PS/2 → evdev) — automatic in rr, no filter

Host: QMP `human-monitor-command sendkey a|b|c|d` after guest prints `KBD_READY`.
Guest: `dd if=/dev/input/event0 bs=24 count=16` (384 B = 16 input_event records),
sha256.

```
k_rec.log   kbd=dad8c35d… (record, shift=auto)
k_rep1.log  kbd=dad8c35d… (replay, QMP present but no keys sent)
k_rep2.log  kbd=dad8c35d…; full log identical incl [2.513607]
```
With `shift=10,sleep=off` + rr=record the guest blocks forever on read (0 events); with
`shift=10,sleep=on` record works (`kbd=de4d2a7d…`).  Plain icount (no rr) works
(`kbd=d909df93…`) but is not replayable.

Command: `python3 kbdq.py k_rec.log 90 --send -icount shift=auto,rr=record,rrfile=k.rr`

## 6. What QEMU refuses outright (measured/heard)

- `-rtc base=localtime` with record/replay: `Record/replay feature is not supported
  for '-rtc base=localtime'`.
- (from mainline source/doc, not re-measured here) `-smp > 1`, `-accel tcg,thread=multi`,
  `-snapshot` are replay blockers (`replay_add_blocker` in `system/vl.c`).

## Files

- `src/init.sh` — guest init (all modes); `src/qrun.sh`, `src/b3_run.sh` — run helpers
  (start qemu, wait for `INIT_DONE`, kill); `src/serq.py`, `src/kbdq.py` — socket-chardev
  and QMP-sendkey drivers.
- `logs/` — 31 raw serial logs referenced above (`*.log`).
- `b3-logs.tgz` — same logs, packed.
- Setup on egress-b: `~/detsim-b3` (kernel `vmlinuz-virt`, `initrd.cpio.gz`, modules
  from alpine `linux-virt-6.6.142-r0.apk`: sd_mod, t10-pi, crc64*, evdev, net_failover,
  failover, virtio_net, virtio_blk, e1000).  `vmlinuz-virt` must be 6.6.142 to match
  the module vermagic.

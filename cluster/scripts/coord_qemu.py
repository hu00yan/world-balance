#!/usr/bin/env python3
"""Lockstep coordinator for real QEMU guests.

The coordinator owns the shared logical clock (global event calendar in virtual
nanoseconds) and the deterministic link model. Each guest is a QEMU TCG
process running guestd as /init; it talks JSON lines over a second serial port
(ttyS1 -> chardev socket). QMP stop/cont gates each guest: it only runs while
executing the event the coordinator assigned, and spins on its icount-backed
CLOCK_MONOTONIC until the shared deadline before executing that event.
"""
import argparse
import heapq
import json
import os
import shutil
import socket
import subprocess
import sys
import time

M64 = (1 << 64) - 1
MUL = 0x9e3779b97f4a7c15


def splitmix64(x):
    x = (x + MUL) & M64
    z = x
    z = ((z ^ (z >> 30)) * 0xbf58476d1ce4e5b9) & M64
    z = ((z ^ (z >> 27)) * 0x94d049bb133111eb) & M64
    return z ^ (z >> 31)


def net_drop(seed, src, dst, pkt):
    r = splitmix64((seed * 1000003 + src * 1009 + dst * 7919 + pkt + MUL) & M64)
    return r % 5 == 0


FAULT_SALT = 0x51ed270b


def fault_drop(seed, src, dst, pkt, at, fault):
    if fault is None or src != fault["node"] or not (fault["from"] <= at < fault["to"]):
        return False
    r = splitmix64((seed * 1000003 + src * 1009 + dst * 7919 + pkt + FAULT_SALT) & M64)
    return r % 100 < fault["pct"]


def fnv1a64(b):
    h = 0xcbf29ce484222325
    for c in b:
        h ^= c
        h = (h * 0x100000001b3) & M64
    return h


class QMP:
    def __init__(self, path, timeout=120):
        deadline = time.time() + timeout
        self.s = None
        self.f = None
        greeted = False
        while time.time() < deadline and not greeted:
            try:
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(path)
                s.settimeout(max(1.0, min(30.0, deadline - time.time())))
                f = s.makefile("rwb")
                line = f.readline()
                if not line:
                    raise OSError("qmp eof before greeting")
                json.loads(line)
                self.s, self.f = s, f
                greeted = True
                break
            except (OSError, TimeoutError, ValueError):
                try:
                    f.close()
                except Exception:
                    pass
                try:
                    s.close()
                except Exception:
                    pass
                time.sleep(0.2)
        if not greeted:
            raise RuntimeError("qmp connect failed: " + path)
        self.s.settimeout(60)
        self.cmd("qmp_capabilities")

    def _read_raw(self):
        line = self.f.readline()
        if not line:
            raise RuntimeError("qmp eof")
        return json.loads(line)

    def _read(self):
        while True:
            obj = self._read_raw()
            if "return" in obj or "error" in obj:
                return obj

    def cmd(self, name, args=None):
        req = {"execute": name}
        if args is not None:
            req["arguments"] = args
        self.f.write((json.dumps(req) + "\n").encode())
        self.f.flush()
        return self._read()

    def close(self):
        try:
            self.f.close()
            self.s.close()
        except Exception:
            pass


class Serial:
    def __init__(self, path, timeout=180):
        deadline = time.time() + timeout
        self.s = None
        while time.time() < deadline:
            try:
                self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                self.s.connect(path)
                break
            except OSError:
                self.s.close()
                time.sleep(0.05)
        if self.s is None:
            raise RuntimeError("serial connect failed: " + path)
        self.s.settimeout(None)
        self.f = self.s.makefile("rwb")

    def send(self, obj):
        self.f.write((json.dumps(obj) + "\n").encode())
        self.f.flush()

    def recv(self):
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("serial eof")
            line = line.strip()
            if not line:
                continue
            try:
                return json.loads(line)
            except Exception:
                continue

    def close(self):
        try:
            self.f.close()
            self.s.close()
        except Exception:
            pass


class Guest:
    def __init__(self, qemu, kernel, initrd, outdir, gid, port_base, vmstate=False):
        self.id = gid
        self.outdir = outdir
        # Unix socket paths must stay below 104 bytes; /tmp is short and local.
        self.ser_path = f"/tmp/wbc-{os.getpid()}-{gid}-ser.sock"
        self.qmp_path = f"/tmp/wbc-{os.getpid()}-{gid}-qmp.sock"
        self.sock_paths = [self.ser_path, self.qmp_path]
        self.console = os.path.join(outdir, f"console_{gid}.log")
        for p in (self.ser_path, self.qmp_path):
            if os.path.exists(p):
                os.unlink(p)
        cmd = [
            qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
            "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
            "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
            "-kernel", kernel, "-initrd", initrd,
            "-cpu", "qemu64,-rdrand,-rdseed",
            "-icount", "shift=10,sleep=off,align=off",
            "-append", "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog",
            "-serial", "file:" + self.console,
            "-chardev", f"socket,id=hs{gid},path={self.ser_path},server=on,wait=off",
            "-serial", f"chardev:hs{gid}",
            "-qmp", f"unix:{self.qmp_path},server=on,wait=off",
        ]
        if vmstate:
            disk = os.path.join(outdir, f"vmstate_{gid}.qcow2")
            qimg = shutil.which("qemu-img") or os.path.join(os.path.dirname(qemu), "qemu-img")
            subprocess.run([qimg, "create", "-f", "qcow2", disk, "64M"],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            cmd += ["-drive", f"file={disk},if=none,id=vmstate{gid},format=qcow2",
                    "-device", f"ide-hd,drive=vmstate{gid}"]
        self.logf = open(os.path.join(outdir, f"qemu_{gid}.stderr"), "wb")
        self.proc = subprocess.Popen(cmd, stdout=self.logf, stderr=self.logf)
        self.serial = None
        self.qmp = None
        self.logs = []
        self.sent_logs = 0

    def open(self):
        self.qmp = QMP(self.qmp_path)
        self.serial = Serial(self.ser_path)

    def hello(self):
        hello = self.serial.recv()
        assert hello.get("type") == "hello"
        self.qmp.cmd("stop")

    def step(self, cmd):
        self.qmp.cmd("cont")
        self.serial.send(cmd)
        out = self.serial.recv()
        while out.get("type") != "out":
            out = self.serial.recv()
        self.qmp.cmd("stop")
        for line in out.get("logs") or []:
            self.logs.append(line)
        return out

    def stop(self, end_ns, command="stop"):
        self.qmp.cmd("cont")
        self.serial.send({"cmd": command, "at": end_ns})
        out = self.serial.recv()
        while out.get("type") != "out":
            out = self.serial.recv()
        for line in out.get("logs") or []:
            self.logs.append(line)
        h = self.serial.recv()
        while h.get("type") != "hash":
            h = self.serial.recv()
        self.qmp.cmd("stop")
        return h

    def finish(self, end_ns):
        return self.stop(end_ns, command="finish")

    def savevm(self, tag):
        r = self.qmp.cmd("human-monitor-command", {"command-line": f"savevm {tag}"})
        out = str(r.get("return", ""))
        if "Error" in out or "error" in out:
            raise RuntimeError(f"savevm failed: {out}")
        return out

    def loadvm(self, tag):
        r = self.qmp.cmd("human-monitor-command", {"command-line": f"loadvm {tag}"})
        out = str(r.get("return", ""))
        if "Error" in out or "error" in out:
            raise RuntimeError(f"loadvm failed: {out}")
        return out

    def close(self):
        try:
            if self.serial:
                self.serial.close()
        except Exception:
            pass
        try:
            if self.qmp:
                self.qmp.close()
        except Exception:
            pass
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
        self.logf.close()
        for p in self.sock_paths:
            try:
                os.unlink(p)
            except OSError:
                pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nodes", type=int, default=1)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--end-ms", type=int, default=20)
    ap.add_argument("--out", default="out/qemu")
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", os.path.join(root, ".cache", "vmlinuz-virt")))
    ap.add_argument("--initrd", default=os.path.join(root, "out", "qemu_initrd.cpio.gz"))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-x86_64") or "/opt/homebrew/bin/qemu-system-x86_64")
    ap.add_argument("--fault-node", type=int, default=-1)
    ap.add_argument("--fault-pct", type=int, default=100)
    ap.add_argument("--fault-from-ms", type=int, default=0)
    ap.add_argument("--fault-to-ms", type=int, default=0)
    ap.add_argument("--snapshot-step", type=int, default=-1,
                    help="checkpoint at this scheduler step, run branch A, loadvm and replay branch B")
    args = ap.parse_args()
    fault = None
    if args.fault_node >= 0:
        fault = {"node": args.fault_node, "pct": args.fault_pct,
                 "from": args.fault_from_ms * 1000000, "to": args.fault_to_ms * 1000000}

    os.makedirs(args.out, exist_ok=True)
    seed = args.seed
    n = args.nodes
    end_ns = args.end_ms * 1000000

    t0 = time.time()
    tt = args.snapshot_step >= 0
    guests = [Guest(args.qemu, args.kernel, args.initrd, args.out, i, 0, vmstate=tt) for i in range(n)]
    for g in guests:
        g.open()
    for g in guests:
        g.hello()
    boot_s = time.time() - t0

    # Event heap: (at, tie, kind, dst, msg). Same ordering as internal/sim.
    heap = []
    tie = 0
    stats = {"steps": 0, "sent": 0, "dropped": 0, "delivered": 0}
    snapshot = None

    def push(at, kind, dst, msg=None):
        nonlocal tie
        if at >= end_ns:
            return
        tie += 1
        heapq.heappush(heap, (at, tie, kind, dst, msg))

    def emit(at, src, wires):
        sent = dropped = 0
        for w in wires or []:
            sent += 1
            m = w["msg"]
            if net_drop(seed, src, m["dst"], m["pkt"]) or fault_drop(seed, src, m["dst"], m["pkt"], at, fault):
                dropped += 1
                continue
            push(at + w["delay_ns"], "msg", m["dst"], {
                "src": m["src"], "dst": m["dst"], "req_seq": m["req_seq"],
                "pkt": m["pkt"], "kind": m["kind"], "payload": m["payload"],
            })
        return sent, dropped

    for i, g in enumerate(guests):
        out = g.step({"cmd": "init", "seed": seed, "id": i, "n": n, "end": end_ns})
        stats["steps"] += 1
        if out.get("timer_at"):
            push(out["timer_at"], "timer", i)
        s_, d_ = emit(0, i, out.get("wires"))
        stats["sent"] += s_
        stats["dropped"] += d_

    def capture():
        nonlocal snapshot
        for g in guests:
            g.savevm("cp1")
        snapshot = {
            "heap": list(heap),
            "tie": tie,
            "stats": dict(stats),
            "loglens": [len(g.logs) for g in guests],
        }

    def drain(snapshot_at):
        nonlocal tie, snapshot
        while heap:
            at, _, kind, dst, msg = heapq.heappop(heap)
            if at >= end_ns:
                break
            cmd = {"cmd": "step", "at": at, "kind": kind}
            if kind == "msg":
                cmd["msg"] = msg
            out = guests[dst].step(cmd)
            stats["steps"] += 1
            if kind == "msg":
                stats["delivered"] += 1
            if not out.get("done"):
                if out.get("timer_at"):
                    push(out["timer_at"], "timer", dst)
                s_, d_ = emit(at, dst, out.get("wires"))
                stats["sent"] += s_
                stats["dropped"] += d_
            if snapshot_at is not None and snapshot is None and stats["steps"] == snapshot_at:
                capture()

    if tt and snapshot is None and stats["steps"] == args.snapshot_step:
        capture()
    drain(args.snapshot_step if tt else None)

    def finish_all():
        hs = []
        for g in guests:
            hs.append(g.finish(end_ns))
        return hs

    def write_traces_and_report(hs, arm):
        ok = True
        for g, h in zip(guests, hs):
            trace_text = "".join(line + "\n" for line in g.logs)
            with open(os.path.join(args.out, f"trace-node{g.id}.txt"), "w") as f:
                f.write(trace_text)
            local_fnv = "%016x" % fnv1a64(trace_text.encode())
            match = local_fnv == h["fnv"]
            ok = ok and match
            print(f"NODE_HASH arm={arm} node={g.id} events={h['events']} fnv1a={h['fnv']} sha256={h['sha']} trace_rehash={local_fnv} match={local_fnv == h['fnv']}")
        return ok

    tt_ok = True
    if tt:
        if snapshot is None:
            print(f"TIME_TRAVEL_FAIL snapshot step {args.snapshot_step} not reached (steps={stats['steps']})")
            sys.exit(1)
        hashes_a = finish_all()
        logs_a = [list(g.logs) for g in guests]
        # Roll both guests back to the checkpoint and restore coordinator state.
        for g in guests:
            g.loadvm("cp1")
        for i, g in enumerate(guests):
            del g.logs[snapshot["loglens"][i]:]
        heap[:] = snapshot["heap"]
        tie = snapshot["tie"]
        stats.clear()
        stats.update(snapshot["stats"])
        drain(None)
        hashes_b = finish_all()
        logs_b = [list(g.logs) for g in guests]
        for i in range(n):
            ha, hb = hashes_a[i], hashes_b[i]
            same = (ha["fnv"] == hb["fnv"] and ha["sha"] == hb["sha"] and logs_a[i] == logs_b[i])
            tt_ok = tt_ok and same
            print(f"TIME_TRAVEL node={i} branchA={ha['fnv']} branchB={hb['fnv']} events={ha['events']} match={'YES' if same else 'NO'}")
        write_traces_and_report(hashes_b, "qemu")
        print(f"TIME_TRAVEL_RESULT {'PASS' if tt_ok else 'FAIL'} snapshot_step={args.snapshot_step} wall_s={time.time()-t0:.2f}")
    else:
        hs = [g.stop(end_ns) for g in guests]
        write_traces_and_report(hs, "qemu")

    wall = time.time() - t0
    print(f"COORD_QEMU seed={seed} nodes={n} end_ns={end_ns} steps={stats['steps']} sent={stats['sent']} delivered={stats['delivered']} dropped={stats['dropped']} boot_s={boot_s:.2f} wall_s={wall:.2f}")
    if tt and not tt_ok:
        sys.exit(1)
    for g in guests:
        g.close()


if __name__ == "__main__":
    main()

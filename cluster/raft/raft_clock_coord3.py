#!/usr/bin/env python3
"""Shared-clock gated 3-node Raft coordinator with optional leader kill fault."""
import argparse
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scripts"))
from coord_qemu import QMP, Serial


def listener(port):
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.bind(("127.0.0.1", port))
    s.listen(1)
    return s


def relay_start(listeners):
    conns = []
    for ls in listeners:
        c, _ = ls.accept()
        conns.append(c)
    lock = threading.Lock()
    alive = [True] * len(conns)

    def pump(i):
        f = conns[i].makefile("rb")
        try:
            while True:
                hdr = f.read(4)
                if not hdr or len(hdr) < 4:
                    break
                n = struct.unpack(">I", hdr)[0]
                data = f.read(n)
                if data is None:
                    break
                with lock:
                    for j, oj in enumerate(conns):
                        if j == i or not alive[j]:
                            continue
                        try:
                            oj.sendall(hdr + data)
                        except OSError:
                            pass
        except OSError:
            return

    for i in range(len(conns)):
        threading.Thread(target=pump, args=(i,), daemon=True).start()
    return conns, alive


def run(args):
    root = os.path.dirname(os.path.abspath(__file__))
    out = args.out
    os.makedirs(out, exist_ok=True)
    n = args.nodes
    ports = [args.port_base + i for i in range(n)]
    listeners = [listener(p) for p in ports]

    qs = []
    for gid in range(n):
        sp = f"/tmp/rc3-{os.getpid()}-{gid}-ser.sock"
        qp = f"/tmp/rc3-{os.getpid()}-{gid}-qmp.sock"
        for p in (sp, qp):
            if os.path.exists(p):
                os.unlink(p)
        ip = f"10.0.0.{gid+1}"
        console = os.path.join(out, f"node{gid}.log")
        cmd = [
            args.qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
            "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
            "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
            "-kernel", args.kernel, "-initrd", args.initrd,
            "-cpu", "qemu64,-rdrand,-rdseed",
            "-icount", f"shift={args.shift},sleep=off,align=off",
            "-append", f"console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 branch={1 if args.fault else 0} nodes={n} fault_k={args.fault_k} id={gid} ip={ip} seed={args.seed} n={args.n}",
            "-serial", "file:" + console,
            "-chardev", f"socket,id=gs{gid},path={sp},server=on,wait=off",
            "-serial", f"chardev:gs{gid}",
            "-qmp", f"unix:{qp},server=on,wait=off",
            "-netdev", f"socket,id=n{gid},connect=127.0.0.1:{ports[gid]}",
            "-device", f"virtio-net-pci,netdev=n{gid},mac=52:54:00:12:34:{gid+1:02x}",
        ]
        errf = open(os.path.join(out, f"qemu{gid}.stderr"), "wb")
        proc = subprocess.Popen(cmd, stdout=errf, stderr=errf)
        qs.append({"proc": proc, "ser": sp, "qmp": qp, "console": console, "sock": None, "q": None, "base": None, "dead": False})

    try:
        conns, alive = relay_start(listeners)
        for g in qs:
            g["q"] = QMP(g["qmp"])
            g["sock"] = Serial(g["ser"])
        for g in qs:
            while True:
                h = g["sock"].recv()
                if h.get("type") == "hello":
                    break
            g["base"] = h["base"]
            g["q"].cmd("stop")
        # sync bases with both/all guests paused
        for g in qs:
            g["q"].cmd("cont")
            g["sock"].send({"cmd": "sync"})
        for g in qs:
            while True:
                r = g["sock"].recv()
                if r.get("type") == "sync":
                    g["base"] = r["base"]
                    break
            g["q"].cmd("stop")

        slice_ns = args.slice_ms * 1_000_000
        max_ns = args.max_virtual_ms * 1_000_000
        D = 0
        max_skew = 0
        killed = None
        fault_sent = False
        t0 = time.time()
        while D < max_ns:
            active = [i for i, g in enumerate(qs) if not g["dead"]]
            if active and all("RAFT_RESULT" in open(qs[i]["console"], errors="ignore").read() for i in active):
                break
            # fault: leader waits at FAULT_READY; coordinator tells it to crash,
            # then freezes the guest once the Raft instance has shut down.
            if args.fault_k >= 0 and killed is None:
                if not fault_sent:
                    marker = f"set k{args.fault_k - 1} "
                    ready = any("FAULT_READY" in open(qs[i]["console"], errors="ignore").read() for i in active)
                    caught_up = all(marker in open(qs[i]["console"], errors="ignore").read() for i in active)
                    if ready and caught_up:
                        for i in active:
                            if "FAULT_READY" in open(qs[i]["console"], errors="ignore").read():
                                qs[i]["sock"].send({"cmd": "fault", "crash": True})
                                fault_sent = True
                                print(f"FAULT_SENT id={i} virtual_ms={D//1_000_000} wall_s={time.time()-t0:.2f}", flush=True)
                                break
                else:
                    for i in active:
                        txt = open(qs[i]["console"], errors="ignore").read()
                        if "FAULT_SHUTDOWN" in txt:
                            qs[i]["q"].cmd("stop")
                            qs[i]["dead"] = True
                            killed = i
                            print(f"FAULT_KILLED id={i} virtual_ms={D//1_000_000} wall_s={time.time()-t0:.2f}", flush=True)
                            break
            active = [i for i, g in enumerate(qs) if not g["dead"]]
            D += slice_ns
            for i in active:
                g = qs[i]
                g["q"].cmd("cont")
                g["sock"].send({"cmd": "runto", "target": g["base"] + D})
            ats = {}

            def waiter(i, g):
                while True:
                    r = g["sock"].recv()
                    if r.get("type") == "done":
                        g["q"].cmd("stop")
                        ats[i] = r["at"]
                        return

            ts = [threading.Thread(target=waiter, args=(i, qs[i])) for i in active]
            for t in ts:
                t.start()
            for t in ts:
                t.join()
            if ats:
                skew = max(ats.values()) - min(ats.values())
                max_skew = max(max_skew, skew)
        wall = time.time() - t0
        results = {}
        for i, g in enumerate(qs):
            if g["dead"] or g.get("faulted"):
                continue
            txt = open(g["console"], errors="ignore").read()
            lines = [l for l in txt.splitlines() if "RAFT_RESULT" in l]
            if lines:
                results[i] = dict(p.split("=") for p in lines[-1].split() if "=" in p)
        print(f"GATED3 wall_s={wall:.2f} virtual_ms_reached={D//1_000_000} max_skew_ms={max_skew/1e6:.2f} killed={killed}")
        for i, r in results.items():
            print(f"RAFT_NODE id={i} cmd_hash={r.get('cmd_hash')} log_hash={r.get('log_hash')} state_hash={r.get('state_hash')} sets={r.get('sets')}")
        expected = n - (1 if killed is not None else 0)
        if len(results) != expected:
            print(f"GATED3_RESULT FAIL got {len(results)} results expected {expected}")
            return None
        vals = {(r.get("cmd_hash"), r.get("log_hash"), r.get("state_hash")) for r in results.values()}
        if len(vals) != 1:
            print("GATED3_RESULT MISMATCH")
            return None
        cmd_h, log_h, state_h = vals.pop()
        print(f"GATED3_RESULT PASS cmd_hash={cmd_h} log_hash={log_h} state_hash={state_h}")
        return {"cmd_hash": cmd_h, "log_hash": log_h, "state_hash": state_h, "killed": killed}
    finally:
        for g in qs:
            try:
                if g["q"]:
                    g["q"].close()
            except Exception:
                pass
            try:
                if g["sock"]:
                    g["sock"].close()
            except Exception:
                pass
            try:
                if g["proc"].poll() is None:
                    g["proc"].kill()
                    g["proc"].wait(timeout=3)
            except Exception:
                pass
        for ls in listeners:
            try:
                ls.close()
            except Exception:
                pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="/tmp/raftguest/gated3")
    ap.add_argument("--nodes", type=int, default=3)
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", os.path.expanduser("~/.capy/work/detsim-lf/vmlinuz-virt")))
    ap.add_argument("--initrd", default=os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "raft_initrd.cpio.gz")))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-x86_64") or "/opt/homebrew/bin/qemu-system-x86_64")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--n", type=int, default=20)
    ap.add_argument("--fault-k", type=int, default=-1,
                    help="print FAULT_READY after this many applied commands (then coordinator kills the leader)")
    ap.add_argument("--fault", action="store_true", help="enable leader kill on FAULT_READY")
    ap.add_argument("--slice-ms", type=int, default=20)
    ap.add_argument("--max-virtual-ms", type=int, default=30000)
    ap.add_argument("--shift", type=int, default=0)
    ap.add_argument("--port-base", type=int, default=16401)
    ap.add_argument("--runs", type=int, default=1)
    args = ap.parse_args()
    if args.fault and args.fault_k < 0:
        args.fault_k = 8
    if not args.fault:
        args.fault_k = -1
    rows = []
    ok = True
    base_out = args.out
    for i in range(args.runs):
        args.out = os.path.join(base_out, f"run{i}")
        r = run(args)
        if r is None:
            ok = False
            rows.append((i, "FAIL", "FAIL", "FAIL"))
            print(f"RAFT3_MATRIX run={i} FAIL", flush=True)
        else:
            rows.append((i, r["cmd_hash"], r["log_hash"], r["state_hash"]))
            print(f"RAFT3_MATRIX run={i} cmd_hash={r['cmd_hash']} log_hash={r['log_hash']} state_hash={r['state_hash']} killed={r['killed']}", flush=True)
    if args.runs > 1:
        same = len({r[1] for r in rows}) == 1 and len({r[2] for r in rows}) == 1 and len({r[3] for r in rows}) == 1
        ok = ok and same
        print("GATED3_MATRIX", "PASS" if same and ok else "FAIL", flush=True)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()

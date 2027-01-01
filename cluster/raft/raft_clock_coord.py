#!/usr/bin/env python3
"""Step both QEMU guests against the same shared virtual deadline.

Each guest runs the unmodified hashicorp/raft driver. A tiny governor
goroutine inside the guest reports its CLOCK_MONOTONIC over /dev/ttyS1. The
coordinator repeatedly pauses both VMs (QMP stop), then lets each run until its
clock reaches the same global virtual deadline `base + D`, then stops them
again. Raft's timeouts therefore see one shared virtual timeline instead of two
independently-accelerating icount clocks.
"""
import argparse
import os
import shutil
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "scripts"))
from coord_qemu import QMP, Serial  # reuse the lockstep coordinator transports


def run(args):
    root = os.path.dirname(os.path.abspath(__file__))
    out = args.out
    os.makedirs(out, exist_ok=True)
    ports = (args.port_a, args.port_b)
    relay = subprocess.Popen([args.relay, str(args.seed), str(ports[0]), str(ports[1]), "0", "0"],
                             stdout=open(os.path.join(out, "relay.log"), "w"), stderr=subprocess.STDOUT)
    time.sleep(0.3)
    qs = []
    for gid in range(2):
        sp = f"/tmp/rclock-{os.getpid()}-{gid}-ser.sock"
        qp = f"/tmp/rclock-{os.getpid()}-{gid}-qmp.sock"
        for p in (sp, qp):
            if os.path.exists(p):
                os.unlink(p)
        ip = "10.0.0.1" if gid == 0 else "10.0.0.2"
        port = ports[0] if gid == 0 else ports[1]
        console = os.path.join(out, f"node{gid}.log")
        cmd = [
            args.qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
            "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
            "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
            "-kernel", args.kernel, "-initrd", args.initrd,
            "-cpu", "qemu64,-rdrand,-rdseed",
            "-icount", f"shift={args.shift},sleep=off,align=off",
            "-append", f"console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 id={gid} ip={ip} seed={args.seed} n={args.n}",
            "-serial", "file:" + console,
            "-chardev", f"socket,id=gs{gid},path={sp},server=on,wait=off",
            "-serial", f"chardev:gs{gid}",
            "-qmp", f"unix:{qp},server=on,wait=off",
            "-netdev", f"socket,id=n{gid},connect=127.0.0.1:{port}",
            "-device", f"virtio-net-pci,netdev=n{gid},mac=52:54:00:12:34:0{gid+1}",
        ]
        errf = open(os.path.join(out, f"qemu{gid}.stderr"), "wb")
        proc = subprocess.Popen(cmd, stdout=errf, stderr=errf)
        qs.append({"proc": proc, "ser": sp, "qmp": qp, "console": console, "sock": None, "q": None, "base": None})

    try:
        for g in qs:
            g["q"] = QMP(g["qmp"])
            g["sock"] = Serial(g["ser"])
        for g in qs:
            h = None
            while True:
                h = g["sock"].recv()
                if h.get("type") == "hello":
                    break
            g["base"] = h["base"]
            g["q"].cmd("stop")
        # Sync bases while both guests are paused so both global clocks start at 0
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
        D = slice_ns
        max_skew = 0
        t0 = time.time()
        while D <= max_ns:
            if all("RAFT_RESULT" in open(g["console"], errors="ignore").read() for g in qs):
                break
            for g in qs:
                g["q"].cmd("cont")
                g["sock"].send({"cmd": "runto", "target": g["base"] + D})
            ats = [None] * len(qs)

            def waiter(idx, g):
                while True:
                    r = g["sock"].recv()
                    if r.get("type") == "done":
                        g["q"].cmd("stop")
                        ats[idx] = r["at"]
                        return

            ts = [threading.Thread(target=waiter, args=(i, g)) for i, g in enumerate(qs)]
            for t in ts:
                t.start()
            for t in ts:
                t.join()
            skew = max(ats) - min(ats)
            max_skew = max(max_skew, skew)
            if D <= slice_ns * 3:
                print(f"SLICE D={D/1e6:.1f}ms ats={[round(a/1e6,2) for a in ats]} skew={skew/1e6:.2f}ms", flush=True)
            D += slice_ns
        wall = time.time() - t0
        res = []
        for g in qs:
            txt = open(g["console"], errors="ignore").read()
            lines = [l for l in txt.splitlines() if "RAFT_RESULT" in l]
            res.append(lines[-1] if lines else "")
        print(f"GATED wall_s={wall:.2f} virtual_ms_reached={D//1_000_000} max_skew_ms={max_skew/1_000_000:.2f}")
        for l in res:
            print(l)
        ok = len(res) == 2 and all(l and "RAFT_RESULT" in l for l in res)
        # compare hashes
        if ok:
            fields = []
            for l in res:
                parts = dict(p.split("=") for p in l.split() if "=" in p)
                fields.append(parts)
            same = (fields[0].get("cmd_hash") == fields[1].get("cmd_hash") and
                    fields[0].get("log_hash") == fields[1].get("log_hash") and
                    fields[0].get("state_hash") == fields[1].get("state_hash"))
            print("GATED_RESULT", "PASS" if same else "MISMATCH")
            return fields[0] if same else None
        print("GATED_RESULT FAIL (missing RAFT_RESULT)")
        return None
    finally:
        for g in qs:
            try:
                if g["q"]:
                    g["q"].close()
                if g["sock"]:
                    g["sock"].close()
            except Exception:
                pass
            try:
                g["proc"].terminate()
                g["proc"].wait(timeout=3)
            except Exception:
                g["proc"].kill()
        relay.terminate()
        relay.wait()


def main():
    ap = argparse.ArgumentParser()
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ap.add_argument("--out", default=os.path.join(root, "out", "raft_gated"))
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", os.path.join(root, ".cache", "vmlinuz-virt")))
    ap.add_argument("--initrd", default=os.path.join(root, "out", "raft_initrd.cpio.gz"))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-x86_64") or "/opt/homebrew/bin/qemu-system-x86_64")
    ap.add_argument("--relay", default=os.path.join(root, "bin", "relay"))
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--n", type=int, default=20)
    ap.add_argument("--slice-ms", type=int, default=20)
    ap.add_argument("--max-virtual-ms", type=int, default=12000)
    ap.add_argument("--port-a", type=int, default=16301)
    ap.add_argument("--port-b", type=int, default=16302)
    ap.add_argument("--shift", type=int, default=0)
    args = ap.parse_args()
    rows = []
    ok = True
    for i in range(args.runs):
        args.out = os.path.join(args.out, f"run{i}")
        r = run(args)
        if r is None:
            ok = False
            rows.append((i, "FAIL", "FAIL", "FAIL"))
        else:
            rows.append((i, r.get("cmd_hash"), r.get("log_hash"), r.get("state_hash")))
    if args.runs > 1:
        for row in rows:
            print(f"RAFT_MATRIX run={row[0]} cmd_hash={row[1]} log_hash={row[2]} state_hash={row[3]}")
        same = len({row[1] for row in rows}) == 1 and len({row[2] for row in rows}) == 1 and len({row[3] for row in rows}) == 1
        ok = ok and same
        print("GATED_MATRIX", "PASS" if same and ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()

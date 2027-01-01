#!/usr/bin/env python3
"""3-node shared-clock Raft multiverse: savevm before a leader crash, then
replay branch A (no fault) and branch B (fault) from the same checkpoint."""
import argparse, os, shutil, socket, struct, subprocess, sys, threading, time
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


def read_results(path):
    try:
        txt = open(path, errors="ignore").read()
    except OSError:
        return []
    out = []
    for l in txt.splitlines():
        if "RAFT_RESULT" in l:
            out.append(dict(p.split("=") for p in l.split() if "=" in p))
    return out


def result_count(path):
    try:
        return sum(1 for l in open(path, errors="ignore") if "RAFT_RESULT" in l)
    except OSError:
        return 0


def settle_console(qs, active, base=None):
    out = True
    for i in active:
        txt = open(qs[i]["console"], errors="ignore").read()
        n = txt.count("RAFT_RESULT")
        if base is not None and n <= base.get(i, 0):
            out = False
        elif n == 0:
            out = False
    return out


def run(args):
    n = args.nodes
    out = args.out
    os.makedirs(out, exist_ok=True)
    ports = [args.port_base + i for i in range(n)]
    listeners = [listener(p) for p in ports]
    qimg = shutil.which("qemu-img") or "/opt/homebrew/bin/qemu-img"
    qs = []
    for gid in range(n):
        sp = f"/tmp/rcb-{os.getpid()}-{gid}-ser.sock"
        qp = f"/tmp/rcb-{os.getpid()}-{gid}-qmp.sock"
        for p in (sp, qp):
            if os.path.exists(p):
                os.unlink(p)
        disk = os.path.join(out, f"vmstate_{gid}.qcow2")
        if os.path.exists(disk):
            os.unlink(disk)
        subprocess.run([qimg, "create", "-f", "qcow2", disk, "64M"], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ip = f"10.0.0.{gid+1}"
        console = os.path.join(out, f"node{gid}.log")
        cmd = [
            args.qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
            "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
            "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
            "-kernel", args.kernel, "-initrd", args.initrd,
            "-cpu", "qemu64,-rdrand,-rdseed",
            "-icount", f"shift={args.shift},sleep=off,align=off",
            "-append", f"console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog gov=1 branch=1 nodes={n} fault_k={args.fault_k} id={gid} ip={ip} seed={args.seed} n={args.n}",
            "-serial", "file:" + console,
            "-chardev", f"socket,id=gs{gid},path={sp},server=on,wait=off",
            "-serial", f"chardev:gs{gid}",
            "-qmp", f"unix:{qp},server=on,wait=off",
            "-drive", f"file={disk},if=none,id=vmstate{gid},format=qcow2",
            "-device", f"ide-hd,drive=vmstate{gid}",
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
        phase = "pre"
        snap_ok = False
        branchA = {}
        branchB = {}
        base_counts = {}
        killed = None
        t0 = time.time()
        while D < max_ns:
            active = [i for i, g in enumerate(qs) if not g["dead"]]
            # wait for branch A/B results
            if phase == "A" and active and settle_console(qs, active):
                for i in active:
                    rr = read_results(qs[i]["console"])
                    if rr:
                        branchA[i] = rr[-1]
                    base_counts[i] = result_count(qs[i]["console"])
                # roll back all guests
                for g in qs:
                    g["q"].cmd("human-monitor-command", {"command-line": "loadvm cp1"})
                for g in qs:
                    g["sock"].send({"cmd": "fault", "crash": True})
                phase = "B"
                killed = None
                print(f"BRANCH_ROLLBACK virtual_ms={D//1_000_000} wall_s={time.time()-t0:.2f}", flush=True)
                # fall through to next slice
            elif phase == "B" and active and settle_console(qs, active, base_counts):
                for i in active:
                    rr = read_results(qs[i]["console"])
                    if rr:
                        branchB[i] = rr[-1]
                break
            # detect pre-snapshot FAULT_READY (node0 blocks waiting for decision)
            if phase == "pre":
                marker = f"set k{args.fault_k - 1} "
                hit = any("FAULT_READY" in open(qs[i]["console"], errors="ignore").read() for i in active)
                caught_up = all(marker in open(qs[i]["console"], errors="ignore").read() for i in active)
                if hit and caught_up:
                    for g in qs:
                        res = g["q"].cmd("human-monitor-command", {"command-line": "savevm cp1"})
                        if "error" in res or "Error" in str(res.get("return", "")):
                            print(f"SNAPSHOT_ERR id={qs.index(g)} {res}", flush=True)
                    for g in qs:
                        g["sock"].send({"cmd": "fault", "crash": False})
                    phase = "A"
                    snap_ok = True
                    print(f"BRANCH_SNAPSHOT virtual_ms={D//1_000_000} wall_s={time.time()-t0:.2f}", flush=True)
                    # next iteration continues gaping
            # in branch B, freeze the crashed leader once it has shut down
            if phase == "B" and killed is None:
                for i in active:
                    if "FAULT_SHUTDOWN" in open(qs[i]["console"], errors="ignore").read():
                        qs[i]["dead"] = True
                        killed = i
                        print(f"BRANCH_CRASH_FROZEN id={i} virtual_ms={D//1_000_000} wall_s={time.time()-t0:.2f}", flush=True)
                        break
                active = [i for i, g in enumerate(qs) if not g["dead"]]
            D += slice_ns
            for i in active:
                g = qs[i]
                g["q"].cmd("cont")
                g["sock"].send({"cmd": "runto", "target": g["base"] + D})
            def waiter(i, g):
                while True:
                    r = g["sock"].recv()
                    if r.get("type") == "done":
                        g["q"].cmd("stop")
                        return
            ts = [threading.Thread(target=waiter, args=(i, qs[i])) for i in active]
            for t in ts:
                t.start()
            for t in ts:
                t.join()

        wall = time.time() - t0
        print(f"BRANCH wall_s={wall:.2f} virtual_ms_reached={D//1_000_000} snapshot={snap_ok} killed={killed}", flush=True)
        def hvals(d):
            return {(r.get("cmd_hash"), r.get("log_hash"), r.get("state_hash")) for r in d.values()}
        ok = snap_ok and len(branchA) == n and len(branchB) == n - (1 if killed is not None else 0)
        if ok:
            a = hvals(branchA); b = hvals(branchB)
            ok = len(a) == 1 and len(b) == 1
            if ok:
                print("BRANCH_A", *next(iter(a)), flush=True)
                print("BRANCH_B", *next(iter(b)), flush=True)
        print(f"BRANCH_RESULT {'PASS' if ok else 'FAIL'} branchA={len(branchA)} branchB={len(branchB)}", flush=True)
        return {"ok": ok, "A": hvals(branchA), "B": hvals(branchB)} if ok else None
    finally:
        for g in qs:
            for k in ("q", "sock"):
                try:
                    if g.get(k):
                        g[k].close()
                except Exception:
                    pass
            try:
                if g["proc"].poll() is None:
                    g["proc"].kill(); g["proc"].wait(timeout=3)
            except Exception:
                pass
        for ls in listeners:
            try: ls.close()
            except Exception: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default="/tmp/raftbranch/run")
    ap.add_argument("--nodes", type=int, default=3)
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", os.path.expanduser("~/.capy/work/detsim-lf/vmlinuz-virt")))
    ap.add_argument("--initrd", default=os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "out", "raft_initrd.cpio.gz")))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-x86_64") or "/opt/homebrew/bin/qemu-system-x86_64")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--n", type=int, default=20)
    ap.add_argument("--fault-k", type=int, default=8)
    ap.add_argument("--slice-ms", type=int, default=20)
    ap.add_argument("--max-virtual-ms", type=int, default=12000)
    ap.add_argument("--shift", type=int, default=0)
    ap.add_argument("--port-base", type=int, default=16421)
    ap.add_argument("--expect-a", default="")
    ap.add_argument("--expect-b", default="")
    ap.add_argument("--runs", type=int, default=1)
    args = ap.parse_args()
    base_out = args.out
    ok = True
    rows = []
    exp_a = tuple(args.expect_a.split(",")) if args.expect_a else None
    exp_b = tuple(args.expect_b.split(",")) if args.expect_b else None
    for i in range(args.runs):
        args.out = os.path.join(base_out, f"run{i}")
        r = run(args)
        if not r:
            ok = False; rows.append((i, None, None)); continue
        av = next(iter(r["A"])) if len(r["A"]) == 1 else None
        bv = next(iter(r["B"])) if len(r["B"]) == 1 else None
        rows.append((i, av, bv))
        if exp_a and r["A"] != {exp_a}:
            print(f"BRANCH_EXPECT FAIL run={i} A got={r['A']} want={exp_a}", flush=True); ok = False
        if exp_b and r["B"] != {exp_b}:
            print(f"BRANCH_EXPECT FAIL run={i} B got={r['B']} want={exp_b}", flush=True); ok = False
    if args.runs > 1:
        same = len({r[1] for r in rows}) == 1 and len({r[2] for r in rows}) == 1 and rows[0][1] is not None and rows[0][2] is not None
        ok = ok and same
        print("BRANCH_MATRIX", "PASS" if ok else "FAIL", flush=True)
    if not ok:
        sys.exit(1)
    if exp_a and exp_b:
        print("BRANCH_EXPECT PASS", flush=True)


if __name__ == "__main__":
    main()

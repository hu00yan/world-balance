#!/usr/bin/env python3
"""Shared-clock gated 4-guest TiDB cluster (pd / tikv / tidb / SQL client).

Each guest runs /init (guestinit): mounts, brings up eth0, starts one real
unmodified TiDB component, and answers the governor JSON protocol on ttyS1.
The coordinator advances a single virtual deadline D in slice_ms steps and
QMP-stops every guest as soon as its governor reaches D.
"""
import argparse, json, os, shutil, socket, struct, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "cluster", "scripts"))
try:
    from coord_qemu import QMP, Serial
except Exception:
    sys.path.insert(0, "/home/boxd/wbapps/wb-src/cluster/scripts")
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
                if not data:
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


ROLES = [
    ("pd", 1024),
    ("tikv", 4096),
    ("tidb", 3072),
    ("client", 512),
]


def run(args):
    out = args.out
    os.makedirs(out, exist_ok=True)
    n = len(ROLES)
    ports = [args.port_base + i for i in range(n)]
    listeners = [listener(p) for p in ports]
    qs = []
    for gid, (role, mem) in enumerate(ROLES):
        sp = f"/tmp/tc-{os.getpid()}-{gid}-ser.sock"
        qp = f"/tmp/tc-{os.getpid()}-{gid}-qmp.sock"
        for p in (sp, qp):
            if os.path.exists(p):
                os.unlink(p)
        ip = f"10.0.0.{gid+1}"
        console = os.path.join(out, f"{role}.log")
        append = ("console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog "
                  f"role={role} id={gid} ip={ip} seed={args.seed}")
        cmd = [
            args.qemu, "-machine", "pc", "-accel", "tcg,thread=single", "-smp", "1",
            "-m", str(mem), "-display", "none", "-no-reboot", "-nodefaults",
            "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
            "-kernel", args.kernel, "-initrd", os.path.join(HERE, f"initrd-{role}.cpio.gz"),
            "-cpu", args.cpu,
            "-icount", f"shift={args.shift},sleep={args.sleepmode},align=off",
            "-append", append,
            "-serial", "file:" + console,
            "-chardev", f"socket,id=gs{gid},path={sp},server=on,wait=off",
            "-serial", f"chardev:gs{gid}",
            "-qmp", f"unix:{qp},server=on,wait=off",
            "-netdev", f"socket,id=n{gid},connect=127.0.0.1:{ports[gid]}",
            "-device", f"virtio-net-pci,netdev=n{gid},mac=52:54:00:12:34:{gid+1:02x}",
        ]
        errf = open(os.path.join(out, f"qemu{gid}.stderr"), "wb")
        proc = subprocess.Popen(cmd, stdout=errf, stderr=errf)
        qs.append({"role": role, "proc": proc, "ser": sp, "qmp": qp, "console": console,
                   "sock": None, "q": None, "base": None, "dead": False})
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
        max_skew = 0
        t0 = time.time()
        fault_role = args.fault_role
        fault_from = args.fault_from_ms * 1_000_000
        fault_to = args.fault_to_ms * 1_000_000
        fault_done = False
        while D < max_ns:
            cli = qs[3]["console"]
            if os.path.exists(cli) and "SQL rows=" in open(cli, errors="ignore").read():
                break
            if any("COMPONENT_EXIT role=pd" in open(qs[0]["console"], errors="ignore").read() for _ in [0]):
                pass
            frozen_idx = -1
            if fault_role and D >= fault_from and D < fault_to:
                for i, g in enumerate(qs):
                    if g["role"] == fault_role:
                        frozen_idx = i
            active = [i for i, g in enumerate(qs) if not g["dead"] and i != frozen_idx]
            if frozen_idx >= 0 and not fault_done:
                qs[frozen_idx]["q"].cmd("stop")
                print(f"FAULT_FREEZE role={fault_role} virtual_ms={D//1_000_000} wall_s={time.time()-t0:.1f}", flush=True)
                fault_done = True
            D += slice_ns
            for i in active:
                g = qs[i]
                g["q"].cmd("cont")
                g["sock"].send({"cmd": "runto", "target": g["base"] + D})
            ats = {}

            def waiter(i, g):
                while True:
                    try:
                        r = g["sock"].recv()
                    except Exception as e:
                        ats[i] = f"ERR {e!r}"
                        return
                    if r.get("type") == "done":
                        g["q"].cmd("stop")
                        ats[i] = r["at"]
                        return

            ts = [threading.Thread(target=waiter, args=(i, qs[i])) for i in active]
            for t in ts:
                t.start()
            for t in ts:
                t.join(timeout=args.slice_wall_s)
            stalled = [i for i, t in zip(active, ts) if t.is_alive()]
            if stalled:
                print(f"STALL D={D//1_000_000} guests={stalled} wall_s={time.time()-t0:.1f}", flush=True)
                break
            nums = {i: v for i, v in ats.items() if isinstance(v, int)}
            if nums:
                skew = max(nums.values()) - min(nums.values())
                max_skew = max(max_skew, skew)
                if args.debug and D <= slice_ns * 12:
                    print(f"SLICE D={D//1_000_000} ats_ms={ {i: round(nums[i]/1e6) for i in nums} } skew_ms={round(skew/1e6)}", flush=True)
            if (D // slice_ns) % args.progress_every == 0:
                print(f"PROGRESS D={D//1_000_000} wall_s={time.time()-t0:.1f} ats={ats}", flush=True)
            if time.time() - t0 > args.max_wall_s:
                print(f"WALL_LIMIT D={D//1_000_000} wall_s={time.time()-t0:.1f}", flush=True)
                break
        wall = time.time() - t0
        print(f"GATED wall_s={wall:.1f} virtual_ms={D//1_000_000} max_skew_ms={max_skew/1e6:.2f}", flush=True)
        for g in qs:
            txt = open(g["console"], errors="ignore").read() if os.path.exists(g["console"]) else ""
            lines = [l for l in txt.splitlines() if ("SQL rows=" in l or "SQL_ERR" in l or "SQL_READY" in l
                     or "COMPONENT_EXIT" in l or "GUEST_START" in l or "COMPONENT_ERR" in l)]
            for l in lines[-4:]:
                print(f"CONSOLE {g['role']}: {l}", flush=True)
        cli = open(qs[3]["console"], errors="ignore").read() if os.path.exists(qs[3]["console"]) else ""
        rows = [l for l in cli.splitlines() if "SQL rows=" in l]
        if not rows:
            print("GATED_RESULT FAIL no SQL result", flush=True)
            return None
        print(f"GATED_RESULT PASS {rows[-1]}", flush=True)
        return rows[-1]
    finally:
        for g in qs:
            try:
                if g["q"]: g["q"].close()
            except Exception: pass
            try:
                if g["sock"]: g["sock"].close()
            except Exception: pass
            try:
                if g["proc"].poll() is None:
                    g["proc"].kill(); g["proc"].wait(timeout=3)
            except Exception: pass
        for ls in listeners:
            try: ls.close()
            except Exception: pass


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(HERE, "out", "run0"))
    ap.add_argument("--kernel", default=os.path.join(HERE, "cache", "vmlinuz-virt"))
    ap.add_argument("--initrd", default=os.path.join(HERE, "tidb_initrd.cpio.gz"))
    ap.add_argument("--qemu", default=shutil.which("qemu-system-x86_64") or "qemu-system-x86_64")
    ap.add_argument("--cpu", default="Haswell-noTSX,-rdrand,-rdseed")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--slice-ms", type=int, default=20)
    ap.add_argument("--max-virtual-ms", type=int, default=60000)
    ap.add_argument("--shift", type=int, default=0)
    ap.add_argument("--port-base", type=int, default=17401)
    ap.add_argument("--debug", action="store_true")
    ap.add_argument("--slice-wall-s", type=float, default=60.0)
    ap.add_argument("--max-wall-s", type=float, default=900.0)
    ap.add_argument("--progress-every", type=int, default=20)
    ap.add_argument("--sleepmode", default="on")
    ap.add_argument("--fault-role", default="")
    ap.add_argument("--fault-from-ms", type=int, default=0)
    ap.add_argument("--fault-to-ms", type=int, default=0)
    args = ap.parse_args()
    r = run(args)
    sys.exit(0 if r else 1)


if __name__ == "__main__":
    main()

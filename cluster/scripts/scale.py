#!/usr/bin/env python3
"""Run coord_qemu.py and record wall time plus peak RSS of QEMU guests."""
import argparse
import os
import subprocess
import sys
import threading
import time


def ps_table():
    out = subprocess.run(["ps", "-eo", "pid,ppid,rss,comm"], capture_output=True, text=True).stdout
    rows = {}
    for line in out.splitlines()[1:]:
        f = line.split(None, 3)
        if len(f) < 4:
            continue
        try:
            pid, ppid, rss = int(f[0]), int(f[1]), int(f[2])
        except ValueError:
            continue
        rows[pid] = (ppid, rss, f[3])
    return rows


def descendants(rows, root):
    kids = {}
    for pid, (ppid, _, _) in rows.items():
        kids.setdefault(ppid, []).append(pid)
    out = []
    stack = [root]
    while stack:
        p = stack.pop()
        out.append(p)
        stack.extend(kids.get(p, []))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nodes", type=int, default=2)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--end-ms", type=int, default=100)
    ap.add_argument("--out", default="out/scale")
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", ""))
    ap.add_argument("--fault-node", type=int, default=-1)
    ap.add_argument("--fault-pct", type=int, default=100)
    ap.add_argument("--fault-from-ms", type=int, default=0)
    ap.add_argument("--fault-to-ms", type=int, default=0)
    args = ap.parse_args()

    cmd = [sys.executable, "-u", "scripts/coord_qemu.py", "--nodes", str(args.nodes),
           "--seed", str(args.seed), "--end-ms", str(args.end_ms), "--out", args.out]
    if args.kernel:
        cmd += ["--kernel", args.kernel]
    if args.fault_node >= 0:
        cmd += ["--fault-node", str(args.fault_node), "--fault-pct", str(args.fault_pct),
                "--fault-from-ms", str(args.fault_from_ms), "--fault-to-ms", str(args.fault_to_ms)]

    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    lines = []

    def reader():
        for line in p.stdout:
            lines.append(line)

    th = threading.Thread(target=reader, daemon=True)
    th.start()
    peak_qemu = 0
    peak_coord = 0
    while p.poll() is None:
        rows = ps_table()
        desc = descendants(rows, p.pid)
        qsum = sum(rows[d][1] for d in desc if d in rows and rows[d][2].startswith("qemu-system"))
        if p.pid in rows:
            peak_coord = max(peak_coord, rows[p.pid][1])
        peak_qemu = max(peak_qemu, qsum)
        time.sleep(0.05)
    th.join(timeout=2)
    wall = time.time() - t0
    sys.stdout.write("".join(lines))
    print(f"SCALE nodes={args.nodes} seed={args.seed} end_ms={args.end_ms} wall_s={wall:.2f} "
          f"peak_qemu_rss_mb={peak_qemu/1024:.1f} peak_coord_rss_mb={peak_coord/1024:.1f} rc={p.returncode}")
    sys.exit(p.returncode)


if __name__ == "__main__":
    main()

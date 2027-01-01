#!/usr/bin/env python3
"""One-command demo: 3-node default-config Raft, no-fault arm, leader crash
arm, and multiverse savevm/loadvm branch replay. Prints the hash matrix."""
import argparse
import os
import re
import subprocess
import sys
import time

EXPECT_NOFAULT = ("13bf853ff64d96b6", "9e490feaa16bbdf2", "a8a2ea79068cdb4e")
EXPECT_CRASH = ("4e543caff6c6ff3f", "9bc848d8f8aa111d", "a8a2ea79068cdb4e")


def run_stream(cmd, cwd, logpath):
    p = subprocess.Popen(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, bufsize=1)
    lines = []
    for line in p.stdout:
        sys.stdout.write(line)
        sys.stdout.flush()
        lines.append(line)
    rc = p.wait()
    with open(logpath, "w") as f:
        f.writelines(lines)
    return rc, "".join(lines)


def rows_from(text, prefix):
    out = []
    for line in text.splitlines():
        if line.startswith(prefix):
            h = re.search(r"cmd_hash=(\S+) log_hash=(\S+) state_hash=(\S+)", line)
            if h:
                out.append(h.groups())
    return out


def rows_branch(text, prefix):
    out = []
    for line in text.splitlines():
        if line.startswith(prefix + " "):
            parts = line.split()
            if len(parts) >= 4:
                out.append((parts[1], parts[2], parts[3]))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--runs", type=int, default=4)
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", ""))
    ap.add_argument("--out", default="/tmp/raft-demo")
    ap.add_argument("--slice-ms", type=int, default=20)
    ap.add_argument("--max-virtual-ms", type=int, default=12000)
    args = ap.parse_args()
    root = os.path.dirname(os.path.abspath(__file__))
    out = args.out
    os.makedirs(out, exist_ok=True)
    t0 = time.time()
    common = [sys.executable, "-u"]

    def coord_script(name, extra):
        return common + [name, "--nodes", "3", "--runs", str(args.runs), "--slice-ms", str(args.slice_ms),
                         "--max-virtual-ms", str(args.max_virtual_ms), "--out", os.path.join(out, name),
                         "--kernel", args.kernel] + extra

    jobs = [
        ("no-fault baseline", coord_script("raft_clock_coord3.py", []), lambda s: rows_from(s, "RAFT3_MATRIX ")),
        ("leader crash at k8", coord_script("raft_clock_coord3.py", ["--fault", "--fault-k", "8", "--out2"]) if False else
         common + ["raft_clock_coord3.py", "--nodes", "3", "--runs", str(args.runs), "--fault", "--fault-k", "8",
                   "--slice-ms", str(args.slice_ms), "--max-virtual-ms", str(args.max_virtual_ms),
                   "--out", os.path.join(out, "crash"), "--kernel", args.kernel],
         lambda s: rows_from(s, "RAFT3_MATRIX ")),
        ("multiverse branch", common + ["raft_clock_branch3.py", "--nodes", "3", "--runs", str(args.runs),
                                        "--slice-ms", str(args.slice_ms), "--max-virtual-ms", str(args.max_virtual_ms),
                                        "--out", os.path.join(out, "branch"), "--kernel", args.kernel,
                                        "--expect-a", ",".join(EXPECT_NOFAULT), "--expect-b", ",".join(EXPECT_CRASH)],
         None),
    ]
    results = {}
    ok = True
    for label, cmd, parser in jobs:
        print(f"\n=== {label} ===", flush=True)
        rc, text = run_stream(cmd, root, os.path.join(out, label.replace(" ", "_") + ".log"))
        if rc != 0:
            ok = False
        if label == "multiverse branch":
            results["branchA"] = rows_branch(text, "BRANCH_A")
            results["branchB"] = rows_branch(text, "BRANCH_B")
        else:
            rows = parser(text)
            key = "nofault" if label.startswith("no-fault") else "crash"
            results[key] = rows
    # validate all runs and print matrix
    def uniq(rows):
        s = {tuple(r) for r in rows}
        return s.pop() if len(s) == 1 else None

    nf = uniq(results.get("nofault", []))
    cr = uniq(results.get("crash", []))
    ba = uniq(results.get("branchA", []))
    bb = uniq(results.get("branchB", []))
    counts = {
        "no-fault baseline": len(results.get("nofault", [])),
        "leader crash at k8": len(results.get("crash", [])),
        "multiverse branch A": len(results.get("branchA", [])),
        "multiverse branch B": len(results.get("branchB", [])),
    }
    ok = ok and nf == EXPECT_NOFAULT and cr == EXPECT_CRASH and ba == EXPECT_NOFAULT and bb == EXPECT_CRASH
    ok = ok and all(v == args.runs for v in counts.values())
    wall = time.time() - t0
    print("\n" + "=" * 100)
    print(f"RAFT DEMO — 3 nodes, unmodified HashiCorp Raft v1.7.2, default config, seed=7, N=20")
    print(f"{'arm':24} {'runs':>4} {'nodes':>6}  {'cmd_hash':18} {'log_hash':18} {'state_hash':18}")
    for name, val, nodes in [
        ("no-fault baseline", nf, "0,1,2"),
        ("leader crash at k8", cr, "1,2"),
        ("multiverse branch A", ba, "0,1,2"),
        ("multiverse branch B", bb, "1,2"),
    ]:
        if val:
            print(f"{name:24} {args.runs:>4} {nodes:>6}  {val[0]:18} {val[1]:18} {val[2]:18}")
        else:
            print(f"{name:24} {args.runs:>4} {nodes:>6}  {'FAIL':18} {'FAIL':18} {'FAIL':18}")
    print(f"\nraft-demo: {'PASS' if ok else 'FAIL'}  wall={wall:.1f}s")
    print("=" * 100)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Run sim and QEMU lockstep twice with the same seed and compare every node hash."""
import argparse
import os
import re
import subprocess
import sys

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
hash_re = re.compile(r"NODE_HASH .*node=(\d+).*fnv1a=([0-9a-f]+)")


def parse_hashes(text):
    out = {}
    for m in hash_re.finditer(text):
        out[int(m.group(1))] = m.group(2)
    return out


def run(cmd, cwd):
    p = subprocess.run(cmd, cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if p.returncode != 0:
        print(p.stdout)
        raise SystemExit(f"command failed: {' '.join(cmd)}")
    return p.stdout


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--nodes", type=int, default=2)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--end-ms", type=int, default=10)
    ap.add_argument("--out", default="out/verify")
    ap.add_argument("--kernel", default=os.environ.get("WB_KERNEL", os.path.join(root, ".cache", "vmlinuz-virt")))
    ap.add_argument("--fault-node", type=int, default=-1)
    ap.add_argument("--fault-pct", type=int, default=100)
    ap.add_argument("--fault-from-ms", type=int, default=0)
    ap.add_argument("--fault-to-ms", type=int, default=0)
    ap.add_argument("--time-travel-step", type=int, default=-1,
                    help="also run a savevm/loadvm branch replay at this scheduler step")
    args = ap.parse_args()

    out = os.path.join(root, args.out)
    os.makedirs(out, exist_ok=True)
    fault = []
    if args.fault_node >= 0:
        fault = ["--fault-node", str(args.fault_node), "--fault-pct", str(args.fault_pct),
                 "--fault-from-ms", str(args.fault_from_ms), "--fault-to-ms", str(args.fault_to_ms)]
    qemu_kernel = ["--kernel", args.kernel] if args.kernel else []

    sim_outs, qemu_outs = [], []
    for tag in ("a", "b"):
        sim_cmd = ["./bin/multid", "sim", "--nodes", str(args.nodes), "--seed", str(args.seed),
                   "--end-ms", str(args.end_ms), "--out", os.path.join(out, f"sim_{tag}")] + fault
        sim_txt = run(sim_cmd, root)
        open(os.path.join(out, f"sim_{tag}.log"), "w").write(sim_txt)
        sim_outs.append(parse_hashes(sim_txt))

        qcmd = [sys.executable, "scripts/coord_qemu.py", "--nodes", str(args.nodes), "--seed", str(args.seed),
                "--end-ms", str(args.end_ms), "--out", os.path.join(out, f"qemu_{tag}")] + qemu_kernel + fault
        qtxt = run(qcmd, root)
        open(os.path.join(out, f"qemu_{tag}.log"), "w").write(qtxt)
        qemu_outs.append(parse_hashes(qtxt))

    ok = True
    for i in range(args.nodes):
        s1, s2 = sim_outs[0].get(i), sim_outs[1].get(i)
        q1, q2 = qemu_outs[0].get(i), qemu_outs[1].get(i)
        eq = (s1 == s2 == q1 == q2 and s1 is not None)
        print(f"node={i} sim1={s1} sim2={s2} qemu1={q1} qemu2={q2} match={'YES' if eq else 'NO'}")
        ok = ok and eq

    if args.time_travel_step >= 0:
        tt_out = os.path.join(out, "qemu_tt")
        tt_cmd = [sys.executable, "scripts/coord_qemu.py", "--nodes", str(args.nodes), "--seed", str(args.seed),
                  "--end-ms", str(args.end_ms), "--out", tt_out, "--snapshot-step", str(args.time_travel_step)] + qemu_kernel + fault
        tt_txt = run(tt_cmd, root)
        open(os.path.join(out, "qemu_tt.log"), "w").write(tt_txt)
        tt_re = re.compile(r"TIME_TRAVEL node=(\d+) branchA=([0-9a-f]+) branchB=([0-9a-f]+) events=\d+ match=(\w+)")
        tt = {}
        for m in tt_re.finditer(tt_txt):
            tt[int(m.group(1))] = (m.group(2), m.group(3), m.group(4))
        tt_ok = True
        for i in range(args.nodes):
            a, b, m = tt.get(i, (None, None, "NO"))
            base = sim_outs[0].get(i)
            eq = (a == b == base and a is not None and m == "YES")
            print(f"time_travel node={i} branchA={a} branchB={b} straight={base} match={'YES' if eq else 'NO'}")
            tt_ok = tt_ok and eq
        print("TIME_TRAVEL:", "PASS" if tt_ok else "FAIL")
        ok = ok and tt_ok

    print("RESULT:", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()

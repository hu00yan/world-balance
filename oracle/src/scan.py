#!/usr/bin/env python3
"""Run a kvd workload attached to inv.c under random tracer fault plans and tally
how often each invariant is checked and fired.

usage: scan.py --bin ./kvd2i_m0 [--ops ops.seed] --n 300 --rng 7 --out out.json
"""
import argparse
import collections
import json
import random
import os
import re
import subprocess

ERR = ["", "EIO", "ENOSPC", "EACCES", "EPERM", "ENXIO", "EINTR", "EBUSY", "EROFS", "ENOMEM", "EFBIG"]
INV = re.compile(r"^INVARIANT (\S+)", re.M)
STAT = re.compile(r"^INVSTAT checks (.*?) fires (.*)$", re.M)
KINDS = ["atomicity", "durability", "recovery_consistency", "monotonicity", "idempotence"]
_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TS = os.environ.get("WB_TRACESAMPLE", os.path.join(_ROOT, "harness", "bin", "tracesample"))


def parse_kv(s):
    return {k: int(v) for k, v in (x.split("=") for x in s.split()) if k}


def run(binpath, ops, plan):
    ei = plan[0] % 11
    dat = plan[1]
    om = (plan[2] & 15) or 15
    jm = plan[3] * 4
    ja = plan[4]
    loss = plan[5] % 101
    delay = plan[6] // 16
    fa = plan[7] or 1
    sd = int.from_bytes(plan[8:16], "little") or 1
    args = [TS, "--trace", "/tmp/scan_f3.tr", "--seed", str(sd), "--fault-at", str(fa)]
    if ei:
        args += ["--disk-errno", "%s@%d,%d" % (ERR[ei], dat or fa, om)]
    if jm and ja:
        args += ["--clock-jump", "%d@%d" % (jm, ja)]
    if loss:
        args += ["--net-loss", str(loss)]
    if delay:
        args += ["--net-delay", str(delay)]
    args += ["--", binpath, ops]
    out = subprocess.run(args, capture_output=True, text=True).stdout
    fired = INV.findall(out)
    m = STAT.search(out)
    checks = parse_kv(m.group(1)) if m else {}
    fires = parse_kv(m.group(2)) if m else {}
    return fired, checks, fires


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--ops", default="ops.seed")
    ap.add_argument("--n", type=int, default=300)
    ap.add_argument("--rng", type=int, default=7)
    ap.add_argument("--out", default="")
    a = ap.parse_args()

    rng = random.Random(a.rng)
    hits = collections.Counter()       # plans where invariant fired at least once
    fires = collections.Counter()      # total violations printed
    checks = collections.Counter()     # total checks evaluated
    ran = 0
    for i in range(a.n):
        p = bytearray(rng.randrange(256) for _ in range(16))
        p[1] = rng.randint(1, 25)
        p[7] = rng.randint(1, 25)
        fired, c, f = run(a.bin, a.ops, bytes(p))
        ran += 1
        for k in KINDS:
            checks[k] += c.get(k, 0)
            fires[k] += f.get(k, 0)
        for k in set(fired):
            hits[k] += 1
    res = {"bin": a.bin, "ops": a.ops, "plans": ran,
           "plans_hit": {k: hits[k] for k in KINDS},
           "total_fires": {k: fires[k] for k in KINDS},
           "total_checks": {k: checks[k] for k in KINDS}}
    print(json.dumps(res, indent=2))
    if a.out:
        open(a.out, "w").write(json.dumps(res, indent=2) + "\n")


if __name__ == "__main__":
    main()

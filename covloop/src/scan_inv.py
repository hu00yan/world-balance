#!/usr/bin/env python3
"""Scan fault plans to tally which invariant kinds can fire."""
import collections
import random
import os
import re
import subprocess
import sys

_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TS = os.environ.get("WB_TRACESAMPLE", os.path.join(_ROOT, "harness", "bin", "tracesample"))
KVD3 = os.environ.get("WB_COVTARGET", os.path.join(_ROOT, "covloop", "bin", "kvd3"))
OPS = os.environ.get("WB_COVOPS", os.path.join(_ROOT, "covloop", "seeds", "ops.seed"))

ERR = ["", "EIO", "ENOSPC", "EACCES", "EPERM", "ENXIO", "EINTR", "EBUSY", "EROFS", "ENOMEM", "EFBIG"]
INV = re.compile(r"^INVARIANT (\S+)", re.M)


def run(plan):
    ei = plan[0] % 11
    dat = plan[1]
    om = (plan[2] & 15) or 15
    jm = plan[3] * 4
    ja = plan[4]
    loss = plan[5] % 101
    delay = plan[6] // 16
    fa = plan[7] or 1
    sd = int.from_bytes(plan[8:16], "little") or 1
    args = [TS, "--trace", "/tmp/scan.tr",
            "--seed", str(sd), "--fault-at", str(fa)]
    if ei:
        args += ["--disk-errno", "%s@%d,%d" % (ERR[ei], dat or fa, om)]
    if jm and ja:
        args += ["--clock-jump", "%d@%d" % (jm, ja)]
    if loss:
        args += ["--net-loss", str(loss)]
    if delay:
        args += ["--net-delay", str(delay)]
    args += ["--", KVD3, OPS]
    out = subprocess.run(args, capture_output=True, text=True).stdout
    return set(INV.findall(out))


rng = random.Random(int(sys.argv[1]) if len(sys.argv) > 1 else 7)
kinds = collections.Counter()
ex = {}
N = int(sys.argv[2]) if len(sys.argv) > 2 else 800
for i in range(N):
    p = bytearray(rng.randrange(256) for _ in range(16))
    p[1] = rng.randint(1, 25)
    p[7] = rng.randint(1, 25)
    ks = run(bytes(p))
    for k in ks:
        kinds[k] += 1
        ex.setdefault(k, p.hex())
print(dict(kinds))
print(ex)

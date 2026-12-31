#!/usr/bin/env python3
"""detsim-F coverage-guided exploration loop.

  seed bytes -> deterministic workload (FTLC-built) -> DynamoRIO drcov basic-block
  coverage -> keep seed if it adds new blocks -> mutate from corpus -> next round.

Arms:
  cov      coverage-guided: corpus grows when a seed adds new blocks; mutate from corpus
  blind    no feedback: always mutate the initial seed
  mixcand  no feedback + occasional fully random candidate bytes

Every iteration records: blocks_total, new_blocks, the workload's behavior hash
(RESULT hash=...), and whether that behavior hash is new for the arm.
"""
import argparse
import json
import os
import random
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DRHOME = os.path.expanduser("~/detsim-F/tools/DynamoRIO-Linux-11.92.20811")
DRRUN = os.path.join(DRHOME, "bin64/drrun")
DRCOV = os.path.join(DRHOME, "tools/lib64/release/libdrcov.so")
TARGETS = {
    "kvd": os.path.expanduser("~/detsim-F/kvd"),
    "vm": os.path.expanduser("~/detsim-F/vm"),
}

LINE_RE = re.compile(r"^module\[\s*(\d+)\]: 0x([0-9a-f]+),\s*(\d+)")
MOD_RE = re.compile(r"^\s+(\d+),\s+(\d+),\s*0x[0-9a-f]+,\s*0x[0-9a-f]+,\s*0x[0-9a-f]+,"
                    r"\s*[0-9a-f]+,\s*0x[0-9a-f]+,\s*(.*)$")
BHV_RE = re.compile(r"hash=([0-9a-f]{16})")


def parse_drcov(path, want_path):
    blocks = set()
    mods = {}
    in_table = False
    with open(path, "r", errors="replace") as f:
        for line in f:
            if line.startswith("Module Table"):
                in_table = True
                continue
            if in_table:
                if line.startswith("Columns:"):
                    continue
                m = MOD_RE.match(line)
                if m:
                    mods[int(m.group(1))] = m.group(3).strip()
                    continue
                in_table = False
            m = LINE_RE.match(line)
            if m:
                if mods.get(int(m.group(1)), "").endswith(want_path):
                    blocks.add((int(m.group(2), 16), int(m.group(3))))
    return blocks


class Runner:
    def __init__(self, target):
        self.target = target
        self.binpath = TARGETS[target]
        self.workdir = os.path.join(ROOT, "run_" + target)
        os.makedirs(self.workdir, exist_ok=True)
        self.seedfile = os.path.join(self.workdir, "seed.bin")
        self.calls = 0

    def run(self, seed_bytes):
        self.calls += 1
        with open(self.seedfile, "wb") as f:
            f.write(seed_bytes)
        for fn in os.listdir(self.workdir):
            if fn.startswith("drcov."):
                os.unlink(os.path.join(self.workdir, fn))
        cmd = [DRRUN, "-c", DRCOV, "-dump_text", "--", self.binpath, self.seedfile]
        p = subprocess.run(cmd, cwd=self.workdir, stdout=subprocess.PIPE,
                           stderr=subprocess.DEVNULL, timeout=30)
        out = p.stdout.decode("utf-8", "replace")
        m = BHV_RE.search(out)
        bh = m.group(1) if m else "none"
        cov = set()
        for fn in os.listdir(self.workdir):
            if fn.startswith("drcov.") and fn.endswith(".log"):
                cov |= parse_drcov(os.path.join(self.workdir, fn), self.target)
        return cov, bh


MUTATORS = ("bitflip", "setbyte", "addbyte", "insert", "delete", "duplicate", "splice", "truncate", "extend")


def mutate(rng, seed, corpus=None, maxlen=128):
    b = bytearray(seed)
    op = rng.choice(MUTATORS)
    if op == "bitflip":
        if not b:
            b.append(rng.randrange(256))
        else:
            i = rng.randrange(len(b))
            b[i] ^= 1 << rng.randrange(8)
    elif op == "setbyte":
        if not b:
            b.append(rng.randrange(256))
        else:
            i = rng.randrange(len(b))
            choices = (0, 1, 2, 7, 8, 15, 16, 0x7f, 0x80, 0xff, rng.randrange(256))
            b[i] = rng.choice(choices)
    elif op == "addbyte":
        if not b:
            b.append(rng.randrange(256))
        else:
            i = rng.randrange(len(b))
            b[i] = (b[i] + rng.choice((-16, -4, -1, 1, 4, 16))) & 0xFF
    elif op == "insert":
        if len(b) < maxlen:
            i = rng.randrange(len(b) + 1)
            b[i:i] = bytes([rng.choice((0, 1, 2, 0x55, 0xff, rng.randrange(256)))])
    elif op == "delete":
        if len(b) > 1:
            del b[rng.randrange(len(b))]
    elif op == "duplicate":
        if b and len(b) < maxlen:
            i = rng.randrange(len(b))
            j = min(len(b), i + rng.randint(1, 8))
            b[i:i] = b[i:j]
    elif op == "splice" and corpus:
        other = rng.choice(corpus)
        if other:
            cut = rng.randint(0, min(len(b), len(other)))
            b[cut:] = other[cut:]
    elif op == "truncate":
        if len(b) > 2:
            b = b[:rng.randint(1, len(b) - 1)]
    elif op == "extend":
        if len(b) < maxlen:
            n = rng.randint(1, 8)
            b.extend(rng.randrange(256) for _ in range(n))
    if not b:
        b.append(rng.randrange(256))
    return bytes(b)


def run_arm(runner, arm, rng_seed, iters, init_seed, maxlen=128):
    rng = random.Random(rng_seed)
    corpus = [init_seed]
    seen_blocks = set()
    seen_bh = set()
    trace = []
    t0 = time.time()

    cov0, bh0 = runner.run(init_seed)
    seen_blocks |= cov0
    seen_bh.add(bh0)
    trace.append({"it": 0, "blocks": len(seen_blocks), "new_blocks": len(cov0),
                  "bh": bh0, "bh_new": True, "t": round(time.time() - t0, 3)})

    for it in range(1, iters + 1):
        if arm == "cov":
            base = rng.choice(corpus)
            cand = mutate(rng, base, corpus, maxlen)
        elif arm == "blind":
            cand = mutate(rng, init_seed, None, maxlen)
        elif arm == "mixcand":
            if rng.random() < 0.15:
                cand = bytes(rng.randrange(256) for _ in range(rng.randint(1, 32)))
            else:
                cand = mutate(rng, init_seed, None, maxlen)
        else:
            raise ValueError(arm)
        cov, bh = runner.run(cand)
        new = cov - seen_blocks
        if arm == "cov" and new:
            corpus.append(cand)
        seen_blocks |= cov
        bh_new = bh not in seen_bh
        if bh_new:
            seen_bh.add(bh)
        trace.append({"it": it, "blocks": len(seen_blocks), "new_blocks": len(new),
                      "bh": bh, "bh_new": bh_new, "t": round(time.time() - t0, 3),
                      "accepted": bool(arm == "cov" and new)})
    return {"arm": arm, "rng_seed": rng_seed, "iters": iters, "final_blocks": len(seen_blocks),
            "corpus": len(corpus), "behaviors": len(seen_bh), "trace": trace,
            "calls": runner.calls}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iters", type=int, default=500)
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--arms", default="cov,blind,mixcand")
    ap.add_argument("--target", default="kvd")
    ap.add_argument("--out", default=None)
    ap.add_argument("--init-hex", default=None)
    args = ap.parse_args()

    if args.init_hex is not None:
        init = bytes.fromhex(args.init_hex)
    elif args.target == "kvd":
        init = b"\x00" + bytes(range(1, 17))
    else:
        init = bytes([0x01, 0x55, 0x01, 0x01, 0x07, 0x06, 0xf5, 0xff])

    runner = Runner(args.target)
    c1, b1 = runner.run(init)
    c2, b2 = runner.run(init)
    assert c1 == c2 and b1 == b2, "non-deterministic run on the same seed"
    print(f"[{args.target}] init seed: {len(c1)} blocks, bh={b1}; deterministic rerun OK",
          file=sys.stderr)

    outpath = args.out or os.path.join(ROOT, f"results_{args.target}.json")
    results = []
    for rep in range(args.reps):
        for arm in args.arms.split(","):
            r = run_arm(runner, arm, 1000 + rep, args.iters, init)
            results.append(r)
            print(f"[{args.target}] rep={rep} arm={arm:8s} blocks={r['final_blocks']:4d} "
                  f"corpus={r['corpus']:3d} behaviors={r['behaviors']:4d} "
                  f"time={r['trace'][-1]['t']:.1f}s", file=sys.stderr)
    out = {"target": args.target, "init_hex": init.hex(), "init_blocks": len(c1),
           "iters": args.iters, "reps": args.reps, "results": results}
    with open(outpath, "w") as f:
        json.dump(out, f)
    print("wrote", outpath, file=sys.stderr)


if __name__ == "__main__":
    main()

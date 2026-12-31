#!/usr/bin/env python3
"""world-balance coverage loop (detsim-seed v1 plan loop).

A seed is an event list (disk errno injection, clock jump, net loss/delay,
sched.pick); the same text file is consumed by `tracesample --seedfile` and can
be hashed / diffed / mutated with seed/detsim_seed.py.

  seed file -> tracesample (reads events, injects faults) -> kvd3 workload
  (traced child) prints COV coverage ids + RESULT behavior hash + INVARIANT
  oracle -> keep seed if it adds coverage (or behavior, for covbh) -> mutate
  the event list -> next round.

Arms:
  cov     coverage-guided (new COV id -> corpus grows)
  covbh   coverage-guided + behavior-hash novelty as a second signal
  blind   no feedback (always mutate the initial seed)

Paths default to this repository layout:
  tracesample  ../harness/bin/tracesample   (override --tracesample / WB_TRACESAMPLE)
  target       ../covloop/bin/kvd3          (override --target)
  ops seed     ../covloop/seeds/ops.seed    (override --ops)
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
ROOT = os.path.dirname(os.path.dirname(HERE))          # repo root
HARNESS = os.environ.get("DETSIM_HARNESS", os.path.join(ROOT, "harness"))
TRACESAMPLE = os.environ.get("WB_TRACESAMPLE",
                             os.path.expanduser(os.path.join(HARNESS, "bin", "tracesample")))
TARGET = os.environ.get("WB_COVTARGET", os.path.join(ROOT, "covloop", "bin", "kvd3"))
OPSEED = os.environ.get("WB_COVOPS", os.path.join(ROOT, "covloop", "seeds", "ops.seed"))

sys.path.insert(0, os.path.join(ROOT, "seed"))
from detsim_seed import Seed, mutate  # noqa: E402

COV_RE = re.compile(r"^COV (.+)$", re.M)
RESULT_RE = re.compile(r"RESULT hash=([0-9a-f]{16}) used=(\d+) violations=(\d+)")
INV_RE = re.compile(r"^INVARIANT (\S+)", re.M)

# initial seed: legacy-equivalent empty event list (seed=0x0101010101010101)
INIT_SEED = Seed(0x0101010101010101, [])


class Runner:
    def __init__(self, workdir, tracesample=None, target=None, ops=None):
        self.workdir = workdir
        os.makedirs(self.workdir, exist_ok=True)
        self.seedpath = os.path.join(self.workdir, "plan.seed")
        self.tracepath = os.path.join(self.workdir, "tr.trace")
        self.tracesample = tracesample or TRACESAMPLE
        self.target = target or TARGET
        self.ops = ops or OPSEED
        self.calls = 0

    def run(self, seed):
        self.calls += 1
        seed.save(self.seedpath)
        cmd = [self.tracesample, "--trace", self.tracepath, "--seedfile", self.seedpath,
               "--", self.target, self.ops]
        try:
            p = subprocess.run(cmd, cwd=self.workdir, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE, timeout=15)
            out = p.stdout.decode("utf-8", "replace")
        except subprocess.TimeoutExpired:
            return set(), "timeout", 0, []
        except OSError as e:
            raise SystemExit("cannot run %s: %s (run `wb build` first)" % (cmd[0], e))
        cov = set()
        m = COV_RE.search(out)
        if m:
            for part in m.group(1).split(","):
                if ":" in part:
                    k, v = part.split(":", 1)
                    if v != "0":
                        cov.add(int(k))
        rm = RESULT_RE.search(out)
        bh = rm.group(1) if rm else "none"
        viol = int(rm.group(3)) if rm else 0
        invs = INV_RE.findall(out)
        return cov, bh, viol, invs


def seed_tag(seed):
    return seed.hash()


def run_arm(runner, arm, rng_seed, iters, init_seed, seed_dir):
    rng = random.Random(rng_seed)
    corpus = [init_seed]
    seen_cov = set()
    seen_bh = set()
    trace = []
    viol_seed = None
    t0 = time.time()

    cov0, bh0, viol0, invs = runner.run(init_seed)
    seen_cov |= cov0
    seen_bh.add(bh0)
    if viol0 and viol_seed is None:
        viol_seed = {"it": 0, "seed": init_seed.dumps(), "hash": seed_tag(init_seed), "invs": invs}
        init_seed.save(os.path.join(seed_dir, "viol_%s_rep%d.seed" % (arm, rng_seed)))
    trace.append({"it": 0, "cov": len(seen_cov), "new_cov": len(cov0), "bh": bh0,
                  "bh_new": True, "violations": viol0, "t": round(time.time() - t0, 3)})

    for it in range(1, iters + 1):
        base = rng.choice(corpus) if arm != "blind" else init_seed
        cand = mutate(rng, base)
        cov, bh, viol, invs = runner.run(cand)
        new_cov = cov - seen_cov
        bh_new = bh not in seen_bh
        accept = False
        if arm == "cov":
            accept = bool(new_cov)
        elif arm == "covbh":
            accept = bool(new_cov) or bh_new
        if accept:
            corpus.append(cand)
        seen_cov |= cov
        seen_bh.add(bh)
        if viol and viol_seed is None:
            viol_seed = {"it": it, "seed": cand.dumps(), "hash": seed_tag(cand), "invs": invs}
            cand.save(os.path.join(seed_dir, "viol_%s_rep%d.seed" % (arm, rng_seed)))
        trace.append({"it": it, "cov": len(seen_cov), "new_cov": len(new_cov),
                      "bh": bh, "bh_new": bh_new, "violations": viol,
                      "accepted": accept, "t": round(time.time() - t0, 3)})
    return {"arm": arm, "rng_seed": rng_seed, "iters": iters, "final_cov": len(seen_cov),
            "corpus": len(corpus), "behaviors": len(seen_bh), "viol_seed": viol_seed,
            "trace": trace, "calls": runner.calls,
            "corpus_hashes": [seed_tag(s) for s in corpus]}


def main():
    ap = argparse.ArgumentParser(description="world-balance coverage loop on detsim-seed v1")
    ap.add_argument("--iters", type=int, default=300)
    ap.add_argument("--reps", type=int, default=3)
    ap.add_argument("--arms", default="covbh,blind")
    ap.add_argument("--out", default=os.path.join(ROOT, "covloop", "results_seed.json"))
    ap.add_argument("--workdir", default=os.path.join(ROOT, "covloop", "run_plan"))
    ap.add_argument("--init-seedfile", default=None)
    ap.add_argument("--tracesample", default=None)
    ap.add_argument("--target", default=None)
    ap.add_argument("--ops", default=None)
    args = ap.parse_args()

    init = Seed.load(args.init_seedfile) if args.init_seedfile else INIT_SEED
    runner = Runner(args.workdir, tracesample=args.tracesample, target=args.target, ops=args.ops)
    seed_dir = os.path.join(args.workdir, "seeds")
    os.makedirs(seed_dir, exist_ok=True)
    init.save(os.path.join(seed_dir, "init.seed"))

    c1, b1, v1, _ = runner.run(init)
    c2, b2, v2, _ = runner.run(init)
    assert c1 == c2 and b1 == b2 and v1 == v2, "non-deterministic run on same seed"
    print("[seed] init hash=%s: %d cov ids, bh=%s, violations=%d; deterministic rerun OK"
          % (init.hash(), len(c1), b1, v1), file=sys.stderr)

    results = []
    for rep in range(args.reps):
        for arm in args.arms.split(","):
            arm = arm.strip()
            r = run_arm(runner, arm, 2000 + rep, args.iters, init, seed_dir)
            results.append(r)
            print("[seed] rep=%d arm=%-6s cov=%3d corpus=%3d behaviors=%4d viol=%s time=%.1fs"
                  % (rep, arm, r["final_cov"], r["corpus"], r["behaviors"],
                     "yes@%d" % r["viol_seed"]["it"] if r["viol_seed"] else "no",
                     r["trace"][-1]["t"]), file=sys.stderr)
    out = {"format": "detsim-seed v1", "init_hash": init.hash(), "init_seed": init.dumps(),
           "init_cov": len(c1), "iters": args.iters, "reps": args.reps, "results": results}
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w") as f:
        json.dump(out, f)
    print("wrote", args.out, file=sys.stderr)


if __name__ == "__main__":
    main()

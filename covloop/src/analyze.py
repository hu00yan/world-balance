#!/usr/bin/env python3
import json
import statistics as st
import sys

FILES = sys.argv[1:] or ["results_vm.json", "r2000.json"]

for fn in FILES:
    d = json.load(open(fn))
    res = d["results"]
    label = d.get("target", fn)
    print("==", label, "iters", d["iters"], "reps", d["reps"], "init_blocks", d["init_blocks"])
    arms = sorted(set(r["arm"] for r in res))
    for arm in arms:
        rs = [r for r in res if r["arm"] == arm]
        fb = [r["final_blocks"] for r in rs]
        bh = [r["behaviors"] for r in rs]
        print("  %-8s blocks mean=%.1f sd=%.1f vals=%s | behaviors mean=%.0f vals=%s"
              % (arm, st.mean(fb), st.pstdev(fb), fb, st.mean(bh), bh))
    cps = [10, 25, 50, 100, 200, 500, 1000, 2000]
    for arm in arms:
        rs = [r for r in res if r["arm"] == arm]
        row = []
        used = []
        for cp in cps:
            if cp <= d["iters"]:
                row.append(round(st.mean(r["trace"][cp]["blocks"] for r in rs), 1))
                used.append(cp)
        print("  traj %-8s @%s: %s" % (arm, used, row))
    covs = [r for r in res if r["arm"] == "cov"]
    if covs:
        r = covs[0]
        newits = [t["it"] for t in r["trace"] if t["new_blocks"] > 0]
        accepted = [t["it"] for t in r["trace"] if t.get("accepted")]
        newbh = [t["it"] for t in r["trace"] if t["bh_new"]]
        print("  cov rep0: newcov_iters=%d first20=%s last=%s accepted=%d new_behavior_iters=%d / %d"
              % (len(newits), newits[:20], newits[-5:], len(accepted), len(newbh), r["iters"] + 1))
        # how many iterations reproduce an already-seen behavior
        rep = (r["iters"] + 1) - len(newbh)
        print("  cov rep0: repeated_behavior_iters=%d (%.1f%%)" % (rep, 100.0 * rep / (r["iters"] + 1)))
    for arm in ("blind", "mixcand"):
        rs = [r for r in res if r["arm"] == arm]
        if rs:
            r = rs[0]
            newbh = [t["it"] for t in r["trace"] if t["bh_new"]]
            print("  %s rep0: distinct_behaviors=%d repeated=%.1f%%"
                  % (arm, len(newbh), 100.0 * (r["iters"] + 1 - len(newbh)) / (r["iters"] + 1)))

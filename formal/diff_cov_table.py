#!/usr/bin/env python3
"""diff_cov_table.py — the empirical literals in Cov.lean vs covloop/README.md.

Cov.lean carries the measured `wb covloop` numbers (kvd fault-plan loop,
2000 iterations x 5 reps) as literals so the empirical lemmas
(`emp_guided_terminal_wins`, `emp_blind_leads_shallow`, ...) are checked by the
Lean kernel. This script re-parses the README tables those literals came from
and fails if they drift.

Checks
  trajectory  §6 "Trajectory (mean ids @ iter)" lines for blind / cov / covbh
              (values scaled x10) and the iteration marks;
  terminal    §7 table rows: final coverage ids per arm (with rep counts) and
              distinct behaviours (covbh per-rep list, blind mean).
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.realpath(__file__))
ROOT = os.path.dirname(HERE)
README = os.path.join(ROOT, "covloop", "README.md")
LEAN = os.path.join(HERE, "Cov.lean")

FAILS = []


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("  FAIL:", what)
    return cond


def lean_list(name):
    src = open(LEAN, encoding="utf-8").read()
    m = re.search(r"def %s : List Nat := \[([^\]]*)\]" % re.escape(name), src)
    if not m:
        raise SystemExit("Cov.lean: list literal %s not found" % name)
    return [int(x) for x in m.group(1).replace(" ", "").split(",") if x]


def lean_nat(name):
    src = open(LEAN, encoding="utf-8").read()
    m = re.search(r"def %s : Nat := (\d+)" % re.escape(name), src)
    if not m:
        raise SystemExit("Cov.lean: nat literal %s not found" % name)
    return int(m.group(1))


def parse_traj(text, arm):
    """'- covbh: 10:26.4 25:28.2 ...' -> (iters, scaled values)."""
    m = re.search(r"^-\s*%s:\s*(.+)$" % re.escape(arm), text, re.M)
    if not m:
        return None, None
    pairs = re.findall(r"(\d+):([0-9.]+)", m.group(1))
    iters = [int(k) for k, _ in pairs]
    vals = [int(round(float(v) * 10)) for _, v in pairs]
    return iters, vals


def main():
    full = open(README, encoding="utf-8").read()
    # §6 is the kvd fault-plan loop (the §3 trajectory lines are a different,
    # 1000-iteration vm run); scope to its result block.
    marker = "### Result (2000 iterations x 5 reps, same budget/RNG seeds)"
    cut = full.find(marker)
    check(cut >= 0, "README: §6 result block marker")
    text = full[cut:] if cut >= 0 else full

    # --- §6 trajectory table
    iters = {arm: parse_traj(text, arm)[0] for arm in ("blind", "cov", "covbh")}
    vals = {arm: parse_traj(text, arm)[1] for arm in ("blind", "cov", "covbh")}
    for arm in ("blind", "cov", "covbh"):
        check(iters[arm] is not None, "README: trajectory line for %s" % arm)
    check(iters["blind"] == iters["cov"] == iters["covbh"], "README: same iter marks")

    pairs = [
        ("empIters", iters["blind"]),
        ("empTrajBlind", vals["blind"]),
        ("empTrajCovbh", vals["covbh"]),
    ]
    for name, want in pairs:
        got = lean_list(name)
        check(got == want, "Cov.lean %s == README %s (lean %s, readme %s)"
              % (name, name, got, want))

    # --- §7 table: final coverage ids and distinct behaviours
    m = re.search(r"^\|\s*covbh\s*\|\s*(\d+)\s*\((\d+) in all (\d+) reps\)\s*\|\s*([^\|]+)\|",
                  text, re.M)
    check(m is not None, "README: covbh terminal row")
    if m:
        covbh_id, rep_id, rep_n, behav = int(m.group(1)), int(m.group(2)), int(m.group(3)), m.group(4)
        check(covbh_id == rep_id, "README: covbh id constant across reps")
        check(lean_list("empCovbhIds") == [covbh_id] * rep_n,
              "Cov.lean empCovbhIds == [%d]*%d" % (covbh_id, rep_n))
        bm = re.search(r"([0-9.]+)\s*\(([^)]*)\)", behav)
        check(bm is not None, "README: covbh behaviour list")
        if bm:
            mean = float(bm.group(1))
            reps = [int(x) for x in bm.group(2).split(",")]
            check(len(reps) == rep_n, "README: covbh behaviour rep count")
            check(abs(sum(reps) / len(reps) - mean) < 1e-9,
                  "README: covbh behaviour mean %s == mean(%s)" % (mean, reps))
            check(lean_list("empCovbhBehav") == reps, "Cov.lean empCovbhBehav == README")

    m = re.search(r"^\|\s*blind\s*\|\s*(\d+)\s*\((\d+) in all (\d+) reps\)\s*\|\s*([0-9.]+)\s*\|",
                  text, re.M)
    check(m is not None, "README: blind terminal row")
    if m:
        blind_id, rep_id, rep_n, mean = int(m.group(1)), int(m.group(2)), int(m.group(3)), float(m.group(4))
        check(blind_id == rep_id, "README: blind id constant across reps")
        check(lean_list("empBlindIds") == [blind_id] * rep_n,
              "Cov.lean empBlindIds == [%d]*%d" % (blind_id, rep_n))
        check(lean_nat("empBlindBehavX10") == int(round(mean * 10)),
              "Cov.lean empBlindBehavX10 == %d" % int(round(mean * 10)))

    if FAILS:
        print("diff_cov_table: %d mismatch(es)" % len(FAILS))
        return 1
    print("diff_cov_table: OK (Cov.lean literals == covloop/README.md §6-7)")
    return 0


if __name__ == "__main__":
    sys.exit(main())

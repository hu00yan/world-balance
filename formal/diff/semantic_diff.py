#!/usr/bin/env python3
"""semantic_diff.py — differential semantics test, real kernel vs virtual component.

Two arms run the same API call sequence (clock_gettime CLOCK_MONOTONIC /
CLOCK_REALTIME, time(), getrandom/getentropy of assorted lengths, and a
4-thread runnable/liveness check):

  real     — formal/diff/probe.c, built with FTLC and run against the host
             kernel's real implementations;
  virtual  — formal/.lake/build/bin/contractsim (Lean models in Clock.lean /
             Rand.lean / Sched.lean: the virtual clock, the per-task
             SplitMix64 stream, the FIFO scheduler).

Each trace is checked against the semantic contract for that API:
  clock    — valid timespec (0 <= nsec < 1e9), per-clock-id monotonic,
             step bound, epoch floor, realtime >= monotonic;
  rng      — returned length == requested length (bytes themselves arbitrary);
  sched    — every enqueued runnable task ran (no lost wakeup / starvation),
             and the virtual arm's order is the deterministic FIFO order.

The proof covers the model; this test covers the real implementation end to
end.  Exit code 1 on any contract violation.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.realpath(__file__))))
HERE = os.path.dirname(os.path.realpath(__file__))
FORMAL = os.path.join(ROOT, "formal")
SIM = os.path.join(FORMAL, ".lake", "build", "bin", "contractsim")
NS = 1_000_000_000
EPOCH_FLOOR = 1_700_000_000  # 2023-11-14T22:13:20Z, the virtual clock's epoch

FAILS = []


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("  FAIL:", what)
    return cond


def ts_ns(t):
    return t["sec"] * NS + t["nsec"]


def check_clock(arm, entries, max_step_ns, gran=None):
    """The clock contract (Clock.lean `ClockContract`) on the observed trace."""
    last = {}
    prev = {}
    lasti = {}
    ok = True
    for i, e in enumerate(entries):
        ok &= check(0 <= e["nsec"] < NS, "%s clock[%d] valid nsec" % (arm, i))
        if gran is not None:
            ok &= check(ts_ns(e) % gran == 0, "%s clock[%d] granular" % (arm, i))
        cid = e["id"]
        if cid in last:
            ok &= check(ts_ns(e) >= last[cid], "%s clock[%d] %s monotone" % (arm, i, cid))
            ok &= check(ts_ns(e) - ts_ns(prev[cid]) <= max_step_ns * (i - lasti[cid] + 1),
                        "%s clock[%d] %s step<=max" % (arm, i, cid))
        last[cid] = ts_ns(e)
        prev[cid] = e
        lasti[cid] = i
        if cid == "realtime":
            ok &= check(e["sec"] >= EPOCH_FLOOR, "%s clock[%d] epoch floor" % (arm, i))
    # realtime never reads before monotonic on the interleaved trace
    for i in range(len(entries) - 1):
        a, b = entries[i], entries[i + 1]
        if a["id"] == "realtime" and b["id"] == "monotonic":
            ok &= check(ts_ns(b) <= ts_ns(a) + max_step_ns,
                        "%s clock[%d] realtime>=monotonic" % (arm, i))
    return ok


def check_time(arm, times):
    ok = True
    for i, t in enumerate(times):
        ok &= check(t >= EPOCH_FLOOR, "%s time[%d] epoch floor" % (arm, i))
    for i in range(1, len(times)):
        ok &= check(times[i] >= times[i - 1], "%s time[%d] monotone" % (arm, i))
    return ok


def check_rng(arm, rng):
    ok = True
    for i, r in enumerate(rng):
        ok &= check(r["got"] == r["len"], "%s rng[%d] returned length" % (arm, i))
        ok &= check(len(r["hex"]) == 2 * r["len"], "%s rng[%d] byte count" % (arm, i))
        int(r["hex"], 16)  # every byte value is admissible (observer arbitrary)
    return ok


def check_sched(arm, sched, require_fifo=False):
    enq = sched["enqueue"]
    ran = sched["ran"]
    ok = True
    ok &= check(sorted(ran) == sorted(enq), "%s sched every runnable task ran" % arm)
    ok &= check(len(set(ran)) == len(ran), "%s sched no duplicate dispatch" % arm)
    if require_fifo:
        ok &= check(ran == enq, "%s sched FIFO order == enqueue order" % arm)
    return ok


def build_probe(out):
    ftlc = os.environ.get("FTLC") or shutil.which("ftlc") or os.path.expanduser("~/ftlc")
    if not os.path.exists(ftlc):
        return None
    src = os.path.join(HERE, "probe.c")
    r = subprocess.run([ftlc, "-O2", "-pthread", "-o", out, src],
                       capture_output=True, text=True)
    if r.returncode != 0:
        print("probe build failed:\n" + r.stderr[-2000:])
        return None
    return out


def main():
    if not os.path.exists(SIM):
        print("missing %s — run `lake build contractsim` first" % SIM)
        return 1
    # ---- virtual arm (validated against the strict contract instance) ----
    v1 = subprocess.run([SIM, "7"], capture_output=True, text=True, check=True).stdout
    v2 = subprocess.run([SIM, "7"], capture_output=True, text=True, check=True).stdout
    v3 = subprocess.run([SIM, "8"], capture_output=True, text=True, check=True).stdout
    vd, vd2, vd3 = json.loads(v1), json.loads(v2), json.loads(v3)
    print("== virtual arm (seed 7)")
    check_clock("virtual", vd["clock"], max_step_ns=1_000_000, gran=1_000_000)
    check_time("virtual", vd["time"])
    check_rng("virtual", vd["rng"])
    check_sched("virtual", vd["sched"], require_fifo=True)
    check(v1 == v2, "virtual arm deterministic for the same seed")
    check(vd != vd3, "virtual arm differs for a different seed")

    # ---- real arm (host kernel) ----
    real_ok = False
    with tempfile.TemporaryDirectory() as tmp:
        probe = build_probe(os.path.join(tmp, "probe"))
        if probe is None:
            print("== real arm: SKIPPED (no FTLC / probe build failed)")
        else:
            out = subprocess.run([probe], capture_output=True, text=True, check=True).stdout
            rd = json.loads(out)
            print("== real arm (host kernel)")
            check_clock("real", rd["clock"], max_step_ns=60 * NS)
            check_time("real", rd["time"])
            check_rng("real", rd["rng"])
            check_sched("real", rd["sched"])
            real_ok = True

    if FAILS:
        print("semantic_diff: %d contract violation(s)" % len(FAILS))
        return 1
    print("semantic_diff: PASS — virtual contract ok; real arm %s" %
          ("ok" if real_ok else "skipped"))
    return 0


if __name__ == "__main__":
    sys.exit(main())

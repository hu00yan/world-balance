#!/usr/bin/env python3
"""Three-way proc/clock/effect composition differential: C, Python, Lean."""
import os, random, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FORMAL = os.path.join(ROOT, "formal")
CSRC = os.path.join(FORMAL, "diff/compose_selftest.c")
CBIN = "/tmp/wb-compose-selftest"
FTLC = os.environ.get("FTLC", "ftlc")

KINDS = ["clockJump", "diskErrno", "netLoss", "netDelay", "procKill", "procPause", "schedPick", "effect"]

def active(e, seq):
    _, s, t = e
    return seq >= s and (t == 0 or seq < t)

def python_compose(seq, ev):
    out = []
    for kind in (1, 2):  # clock, disk first
        idx = next((i for i, e in enumerate(ev) if e[0] == kind and active(e, seq)), -1)
        out.append(idx)
    for kind in (3, 4):  # net last
        idx = -1
        for i, e in enumerate(ev):
            if e[0] == kind and active(e, seq): idx = i
        out.append(idx)
    for kind in (5, 6, 7, 8):
        idx = next((i for i, e in enumerate(ev) if e[0] == kind and active(e, seq)), -1)
        out.append(idx)
    return out

def main():
    rnd = random.Random(20270102)
    cases = []
    for _ in range(60):
        seq = rnd.randrange(0, 6)
        ev = []
        for _ in range(rnd.randrange(0, 10)):
            k = rnd.randrange(1, 9)
            s = rnd.randrange(0, 4)
            t = rnd.choice([0, rnd.randrange(1, 7)])
            ev.append((k, s, t))
        cases.append((seq, ev))
    inp = [str(len(cases))]
    for seq, ev in cases:
        inp.append(f"{seq} {len(ev)}")
        for k, s, t in ev:
            inp.append(f"{k} {s} {t}")
    subprocess.run([FTLC, "-o", CBIN, CSRC], check=True)
    c_lines = subprocess.run([CBIN], input="\n".join(inp) + "\n", text=True,
                             capture_output=True, check=True).stdout.splitlines()
    for i, (seq, ev) in enumerate(cases):
        want = python_compose(seq, ev)
        cgot = [int(x) for x in c_lines[i].split()[1:]]
        if cgot != want:
            print("C/PY MISMATCH", i, want, cgot)
            return 1
    lp = os.path.join(FORMAL, "diff/_compose_check.lean")
    lines = ["import Fault", "open DetsimFault", "def ev (k : Kind) (s t : Nat) : Event := {kind := k, start := s, stop := t, count := 0, pct := 0, path := \"\"}"]
    names = [".clockJump", ".diskErrno", ".netLoss", ".netDelay", ".procKill", ".procPause", ".schedPick", ".effect"]
    for i, (seq, ev) in enumerate(cases):
        es = ", ".join(f"ev {names[k-1]} {s} {t}" for k, s, t in ev)
        want = python_compose(seq, ev)
        w = "[" + ", ".join("none" if x < 0 else f"some {x}" for x in want) + "]"
        lines.append(f"example : composeIdx [{es}] {seq} = {w} := by native_decide")
    with open(lp, "w") as f:
        f.write("\n".join(lines) + "\n")
    try:
        r = subprocess.run(["lake", "env", "lean", "diff/_compose_check.lean"], cwd=FORMAL,
                           capture_output=True, text=True)
        if r.returncode != 0:
            print("LEAN FAILED:\n" + r.stdout[-2000:] + r.stderr[-2000:])
            return 1
    finally:
        try: os.remove(lp)
        except OSError: pass
    print(f"compose_diff: OK ({len(cases)}/{len(cases)} C==Python==Lean)")
    return 0

if __name__ == "__main__":
    sys.exit(main())

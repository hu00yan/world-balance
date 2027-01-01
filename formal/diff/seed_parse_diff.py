#!/usr/bin/env python3
"""Generated parser differential: wb seed parser vs Python seed twin."""
import os, random, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WB = os.path.join(ROOT, "wb")
PY = os.path.join(ROOT, "seed/detsim_seed.py")

def run(args):
    r = subprocess.run(args, capture_output=True, text=True)
    return r.returncode, r.stdout.strip(), r.stderr.strip()

def main():
    if not os.path.exists(WB):
        print("seed_parse_diff: SKIP (wb not built)")
        return 0
    rnd = random.Random(20270103)
    cases = []
    for _ in range(120):
        op = rnd.choice(["clock.jump", "disk.errno", "net.loss", "net.delay",
                         "sched.pick", "proc.kill", "proc.pause", "effect.rand"])
        if op == "clock.jump":
            line = f"clock.jump at={rnd.randrange(1,30)} ms={rnd.randrange(0,10000)}"
        elif op == "disk.errno":
            line = f"disk.errno at={rnd.randrange(1,30)} errno={rnd.choice(['EIO','EINVAL',5])} ops={rnd.choice(['write','fsync','write,fsync'])} count={rnd.randrange(0,4)}"
            if rnd.random() < 0.3: line += f" pct={rnd.choice([1,50,99])}"
            if rnd.random() < 0.3: line += f" path={rnd.choice(['/tmp/x','/data/*'])}"
        elif op == "net.loss":
            line = f"net.loss at={rnd.randrange(1,30)} pct={rnd.randrange(1,100)}"
        elif op == "net.delay":
            line = f"net.delay at={rnd.randrange(1,30)} ms={rnd.randrange(0,500)}"
        elif op == "sched.pick":
            line = f"sched.pick actor={rnd.randrange(0,4)} at={rnd.randrange(1,30)}"
        elif op == "proc.kill":
            line = f"proc.kill at={rnd.randrange(1,30)} actor={rnd.randrange(0,4)} count={rnd.randrange(0,4)} signal={rnd.choice([0,9,15])}"
        elif op == "proc.pause":
            line = f"proc.pause at={rnd.randrange(1,30)} actor={rnd.randrange(0,4)} until={rnd.randrange(1,40)}"
        else:
            line = f"effect.rand at={rnd.randrange(1,30)} value={rnd.randrange(0,999)}"
        if rnd.random() < 0.45:
            kind = rnd.randrange(4)
            if kind == 0: line = line.replace(op, "bogus.op")
            elif kind == 1: line += " mystery=1"
            elif kind == 2: line += " at=notnum"
            else: line = line.split()[0] + " at="
        cases.append(line)
    bad = 0
    with tempfile.TemporaryDirectory() as td:
        for i, line in enumerate(cases):
            path = os.path.join(td, f"c{i}.seed")
            with open(path, "w") as f:
                f.write("# detsim-seed v1 seed=1\n" + line + "\n")
            wrc, wout, werr = run([WB, "seed", "check", path])
            prc, pout, perr = run(["python3", PY, "hash", path])
            wok, pok = (wrc == 0), (prc == 0)
            if wok != pok:
                print("ACCEPT MISMATCH", i, repr(line), "wb=", wrc, wout, werr, "py=", prc, pout, perr)
                return 1
            if wok:
                w = wout.split("hash=")[-1].split()[0]
                p = pout.splitlines()[0].strip()
                if w != p:
                    print("HASH MISMATCH", i, repr(line), w, p)
                    return 1
    print(f"seed_parse_diff: OK ({len(cases)}/{len(cases)} generated cases)")
    return 0

if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""C <-> Lean vector check for disk.errno path glob matching."""
import os, random, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FORMAL = os.path.join(ROOT, "formal")
CSRC = os.path.join(FORMAL, "diff/glob_selftest.c")
CBIN = "/tmp/wb-glob-selftest"
FTLC = os.environ.get("FTLC", "ftlc")

def main():
    rnd = random.Random(20270104)
    pairs = []
    alphabet = "ab/*?"
    chars = "ab/"
    for _ in range(600):
        p = "".join(rnd.choice(alphabet) for _ in range(rnd.randrange(1, 7)))
        s = "".join(rnd.choice(chars) for _ in range(rnd.randrange(1, 7)))
        pairs.append((p, s))
    inp = [str(len(pairs))] + [f"{p} {s}" for p, s in pairs]
    subprocess.run([FTLC, "-o", CBIN, CSRC], check=True)
    got = subprocess.run([CBIN], input="\n".join(inp) + "\n", text=True,
                         capture_output=True, check=True).stdout.splitlines()
    vals = [int(line.split()[1]) for line in got]
    lines = ["import Fault", "open DetsimFault", "",
             "def globPairs : List (String × String × Bool) := ["]
    for (p, s), v in zip(pairs, vals):
        lines.append('  ("%s", "%s", %s),' % (p, s, "true" if v else "false"))
    lines += ["]", "",
              "theorem globPairs_ok :",
              "    globPairs.all (fun (p, s, b) => globMatch p.toList s.toList == b) = true := by",
              "  native_decide", ""]
    out = os.path.join(FORMAL, "GlobVectors.lean")
    with open(out, "w") as f:
        f.write("\n".join(lines))
    r = subprocess.run(["lake", "env", "lean", "GlobVectors.lean"], cwd=FORMAL,
                       capture_output=True, text=True)
    if r.returncode != 0:
        print("LEAN GLOB VECTOR FAILED:\n" + r.stdout[-2000:] + r.stderr[-2000:])
        return 1
    print(f"glob_diff: OK ({len(pairs)}/{len(pairs)} C==Lean vectors)")
    return 0

if __name__ == "__main__":
    sys.exit(main())

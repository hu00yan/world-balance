#!/usr/bin/env python3
"""diff_seed_hash.py — differential check: Lean model vs Python twin.

Compares the Lean `seedhash` executable (`formal/Seed.lean` + `SeedMain.lean`)
against `seed/detsim_seed.py` on every text seed in the repository and on a
deterministic generated/mutated corpus.  Both the canonical text (`show`) and
the FNV-1a hash (`hash`) must match byte for byte.  Exit code 1 on any
mismatch, so CI fails red.
"""
import os
import random
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.realpath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "seed"))
import detsim_seed as ds  # noqa: E402

LEAN = os.path.join(ROOT, "formal", ".lake", "build", "bin", "seedhash")


def lean(cmd, path):
    r = subprocess.run([LEAN, cmd, path], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("seedhash %s failed: %s" % (cmd, r.stderr))
    return r.stdout


def check_file(path, label):
    try:
        with open(path, encoding="utf-8") as f:
            text = f.read()
    except UnicodeDecodeError:
        return None
    try:
        seed = ds.Seed.loads(text)
    except ds.SeedError:
        # not a detsim-seed document (oracle/seeds/*.seed are binary workload op scripts)
        return None
    py_hash = seed.hash()
    lean_hash = lean("hash", path).strip()
    py_text = seed.canonical()
    lean_text = lean("show", path)
    if py_hash != lean_hash or py_text != lean_text:
        print("MISMATCH %s" % label)
        print("  py   hash=%s" % py_hash)
        print("  lean hash=%s" % lean_hash)
        if py_text != lean_text:
            print("  canonical text differs:\n--- py ---\n%s--- lean ---\n%s" % (py_text, lean_text))
        return False
    return True


def main():
    if not os.path.exists(LEAN):
        print("missing %s — run `lake build seedhash` first" % LEAN)
        return 1
    files = []
    for sub in ("seed/examples", "oracle/seeds", "harness/tests/seeds"):
        d = os.path.join(ROOT, sub)
        if os.path.isdir(d):
            for name in sorted(os.listdir(d)):
                if name.endswith(".seed"):
                    files.append(os.path.join(d, name))
    ok = bad = 0
    for p in files:
        r = check_file(p, os.path.relpath(p, ROOT))
        if r is None:
            continue
        if r:
            ok += 1
        else:
            bad += 1

    bases = []
    for p in files:
        try:
            with open(p, encoding="utf-8") as f:
                ds.Seed.loads(f.read())
            bases.append(p)
        except (UnicodeDecodeError, ds.SeedError):
            pass
    if not bases:
        print("no readable seed files")
        return 1
    with tempfile.TemporaryDirectory() as tmp:
        out = os.path.join(tmp, "t.seed")
        for i in range(150):
            src = bases[i % len(bases)]
            s = ds.Seed.load(src)
            if i % 2:
                s = ds.mutate(random.Random(i), s)
            s.save(out)
            if check_file(out, "fuzz#%d (%s)" % (i, os.path.basename(src))):
                ok += 1
            else:
                bad += 1
        # legacy 16-byte plans -> seed file (frombytes), 40 cases
        for i in range(40):
            plan = bytes(random.Random(1000 + i).randrange(256) for _ in range(16))
            s = ds.frombytes_legacy(plan)
            s.save(out)
            if check_file(out, "frombytes#%d" % i):
                ok += 1
            else:
                bad += 1

    print("diff_seed_hash: %d agree, %d mismatch" % (ok, bad))
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

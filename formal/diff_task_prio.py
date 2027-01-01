#!/usr/bin/env python3
"""diff_task_prio.py — SchedPick.lean `taskPrio` vectors vs the kernel C source.

The kernel's `task_prio` (kernel/arm64/src/detsched2.bpf.c) is an FNV-1a fold
of the 16-byte `comm`, seeded with `0x14650fb0739d0383 ^ seed`, prime
`1099511628211`, then the `>> 33` / `* 0xff51afd7ed558ccd` / `>> 33` mixer.

This script
  1. reads those constants from the C file and fails if they changed shape;
  2. recomputes `task_prio` in Python for the pinned vectors;
  3. reads the pinned vectors and expected values out of `SchedPick.lean`
     (`taskPrio <seed> (commBytes [...]) = <value>` theorems) and checks each
     one against the Python recomputation and the bucket (`& 3`).
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.realpath(__file__))
ROOT = os.path.dirname(HERE)
CSRC = os.path.join(ROOT, "kernel", "arm64", "src", "detsched2.bpf.c")
LEAN = os.path.join(HERE, "SchedPick.lean")

OFS = 1469598103934665603
PRIME = 1099511628211
MIX = 0xFF51AFD7ED558CCD
MASK = (1 << 64) - 1

FAILS = []


def check(cond, what):
    if not cond:
        FAILS.append(what)
        print("  FAIL:", what)
    return cond


def task_prio(seed, comm):
    h = (OFS ^ seed) & MASK
    comm = (bytes(comm) + b"\0" * 16)[:16]
    for b in comm:
        h = ((h ^ b) * PRIME) & MASK
    h ^= h >> 33
    h = (h * MIX) & MASK
    h ^= h >> 33
    return h


def main():
    c = open(CSRC, encoding="utf-8", errors="replace").read()
    for pat, what in [
        (r"1469598103934665603ULL", "offset basis 1469598103934665603"),
        (r"1099511628211ULL", "FNV prime 1099511628211"),
        (r"0xff51afd7ed558ccdULL", "mixer 0xff51afd7ed558ccd"),
        (r"h\s*\^=\s*h\s*>>\s*33", "h ^= h >> 33 shift"),
        (r"i\s*<\s*16", "16-byte comm loop"),
    ]:
        check(re.search(pat, c) is not None, "kernel C source: %s present" % what)

    src = open(LEAN, encoding="utf-8").read()
    vecs = re.findall(
        r"theorem\s+(taskPrio_vec_\w+)\s*:\s*\n?\s*taskPrio\s+(\d+)\s*\(commBytes\s*\[([0-9,\s]+)\]\)\s*=\s*\n?\s*(\d+)\s*:=\s*by decide",
        src)
    check(len(vecs) >= 5, "SchedPick.lean: pinned taskPrio vectors present (found %d)" % len(vecs))
    for name, seed, comm_s, val_s in vecs:
        seed = int(seed)
        comm = [int(x) for x in comm_s.replace(" ", "").split(",") if x != ""]
        val = int(val_s)
        want = task_prio(seed, comm)
        check(val == want,
              "%s: Lean %d == python %d (seed %d, comm %s)" % (name, val, want, seed, comm))
        check(val & 3 == task_prio(seed, comm) & 3, "%s: bucket consistent" % name)

    # the bucket vector theorems must agree with the prio vector's low 3 bits
    buckets = re.findall(
        r"theorem\s+(prioBucket_vec_\w+)\s*:\s*\n?\s*prioBucket\s+(\d+)\s*\(commBytes\s*\[([0-9,\s]+)\]\)\s*=\s*(\d+)",
        src)
    check(len(buckets) >= 3, "SchedPick.lean: pinned prioBucket vectors present")
    for name, seed, comm_s, val_s in buckets:
        seed = int(seed)
        comm = [int(x) for x in comm_s.replace(" ", "").split(",") if x != ""]
        want = task_prio(seed, comm) & 3
        check(int(val_s) == want,
              "%s: Lean %s == python task_prio & 3 = %d" % (name, val_s, want))

    if FAILS:
        print("diff_task_prio: %d mismatch(es)" % len(FAILS))
        return 1
    print("diff_task_prio: OK (%d prio vectors, %d bucket vectors == kernel C constants)"
          % (len(vecs), len(buckets)))
    return 0


if __name__ == "__main__":
    sys.exit(main())

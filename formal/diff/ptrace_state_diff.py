#!/usr/bin/env python3
"""Generated differential for shared/ptrace_state.h selectors."""
import os, random, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC = os.path.join(ROOT, "formal/diff/ptrace_state_selftest.c")
BIN = "/tmp/wb-ptrace-state-diff"
FTLC = os.environ.get("FTLC", "ftlc")

def roll(seed, seq):
    h = 0xcbf29ce484222325
    b = seed.to_bytes(8, "little") + seq.to_bytes(8, "little")
    for x in b:
        h ^= x
        h = (h * 0x100000001b3) & ((1 << 64) - 1)
    return h % 100

def active(e, seq):
    return seq >= e["at"] and (e["until"] == 0 or seq < e["until"])

def count_allows(used, count):
    return count == 0 or used < count

def pct_fires(pct, seed, seq):
    if pct == 0:
        return False
    return roll(seed, seq) < pct

def op_matches(ops, nr):
    if ops & 1 and nr in (1, 18): return True
    if ops & 2 and nr in (74, 75, 277): return True
    if ops & 4 and nr in (2, 257): return True
    if ops & 8 and nr in (0, 17): return True
    return False

def is_stdio(nr, fd):
    return nr in (0, 1, 17, 18, 74, 75, 277) and 0 <= fd <= 2

def select(ev, seq, seed, nr=1, fd=4):
    def kind(k): return [e for i, e in enumerate(ev) if e["kind"] == k]
    out = {}
    idx = -1; val = 0
    for i, e in enumerate(ev):
        if e["kind"] == 1 and not e["fired"] and active(e, seq):
            e["fired"] = 1; idx = i; val = e["value"]; break
    out["clock"] = (idx, val)
    chosen = -1
    for i, e in enumerate(ev):
        if e["kind"] == 3 and active(e, seq):
            e["fired"] = 1; chosen = i
    out["nl"] = (chosen, ev[chosen]["value"] if chosen >= 0 else 0)
    chosen = -1
    for i, e in enumerate(ev):
        if e["kind"] == 4 and active(e, seq):
            e["fired"] = 1; chosen = i
    out["nd"] = (chosen, ev[chosen]["value"] if chosen >= 0 else 0)
    chosen = -1; chosen_idx = -1
    for i, e in enumerate(ev):
        if e["kind"] != 2 or e["value"] == 0: continue
        if not active(e, seq): continue
        if not count_allows(e["fired"], e["count"]): continue
        if e["pct"] > 0 and not pct_fires(e["pct"], seed, seq): continue
        if is_stdio(nr, fd): continue
        if not op_matches(e["ops"], nr): continue
        if not e["path_ok"]: continue
        e["fired"] += 1; chosen_idx = i; chosen = e["value"]; break
    out["disk"] = (chosen_idx, chosen if chosen_idx >= 0 else 0)
    chosen = -1
    for i, e in enumerate(ev):
        if e["kind"] == 6 and active(e, seq) and e["actor"] == 0 and e["until"] != 0:
            chosen = i; break
    out["pp"] = (chosen, ev[chosen]["until"] if chosen >= 0 else 0)
    chosen = -1
    for i, e in enumerate(ev):
        if e["kind"] != 5 or not active(e, seq): continue
        if not count_allows(e["fired"], e["count"]): continue
        if e["actor"] != 0: continue
        chosen = i; break
    out["pk"] = (chosen, (ev[chosen]["signal"] or 9) if chosen >= 0 else 0)
    return out

def main():
    rnd = random.Random(20270101)
    cases = []
    for _ in range(800):
        seq = rnd.randrange(0, 8)
        seed = rnd.randrange(1, 1000)
        n = rnd.randrange(0, 12)
        ev = []
        for _ in range(n):
            k = rnd.choice([1, 2, 3, 4, 5, 6, 7, 8])
            e = {
                "kind": k,
                "at": rnd.randrange(0, 5),
                "until": rnd.choice([0, rnd.randrange(1, 9)]),
                "count": rnd.choice([0, 0, 1, 2]),
                "pct": rnd.choice([0, 0, 20, 50, 99]),
                "fired": 0,
                "ops": rnd.choice([0, 1, 2, 4, 8, 5, 15]),
                "value": rnd.choice([0, 1, 5, 7, 9]),
                "actor": rnd.choice([0, 0, 1, 2]),
                "signal": rnd.choice([0, 9, 15]),
                "path_ok": rnd.choice([0, 1, 1]),
            }
            ev.append(e)
        cases.append((seq, seed, ev))
    inp = [str(len(cases))]
    for seq, seed, ev in cases:
        inp.append(f"{seq} {seed} {len(ev)}")
        for e in ev:
            inp.append(f"{e['kind']} {e['at']} {e['until']} {e['count']} {e['pct']} {e['fired']} {e['ops']} {e['value']} {e['actor']} {e['signal']} {e['path_ok']}")
    subprocess.run([FTLC, "-o", BIN, SRC], check=True)
    got = subprocess.run([BIN], input="\n".join(inp) + "\n", text=True, capture_output=True, check=True).stdout.splitlines()
    ok = 0
    for i, (seq, seed, ev0) in enumerate(cases):
        ev = [dict(e) for e in ev0]
        want = select(ev, seq, seed)
        w = "%d %d %d %d %d %d %d %d %d %d %d %d %d" % (
            i, *want["clock"], *want["nl"], *want["nd"], *want["disk"], *want["pp"], *want["pk"])
        if got[i] != w:
            print("MISMATCH", i)
            print("want", w)
            print("got ", got[i])
            return 1
        ok += 1
    print(f"ptrace_state_diff: OK ({ok}/{len(cases)} generated cases)")
    return 0

if __name__ == "__main__":
    sys.exit(main())

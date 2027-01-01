#!/usr/bin/env python3
"""detsim_seed.py — Python twin of the C "detsim-seed v1" plan format.

A seed is an ordered list of events (schedule decisions, fault injection,
clock jumps, network loss/delay, lane-A effect table entries):

    # detsim-seed v1 seed=1
    clock.jump at=7 ms=5000
    disk.errno at=10 errno=EIO ops=write,fsync count=1
    net.loss   at=1 pct=25
    net.delay  at=1 ms=5
    sched.pick actor=2 at=3
    effect.rand at=4 value=deadbeef

Canonical text = "seed=<n>\\n" + canonical event lines sorted by (at, line),
hashed with FNV-1a 64.  The C implementations live in detsim_ptrace.c
(ds_plan_load_file / ds_plan_hash) and detsim_trace.h (dt_seed_load);
tests/seed_check.sh cross-checks all three on the same file.

CLI:
    detsim_seed.py hash   <seed>          canonical hash (hex)
    detsim_seed.py show   <seed>          canonical form
    detsim_seed.py diff   <a.seed> <b.seed>
    detsim_seed.py mutate <seed> --rng N [--out FILE]
    detsim_seed.py frombytes <hex>        legacy 16-byte F plan -> seed file
"""
import json
import random
import sys

FNV_OFFSET = 0xcbf29ce484222325
FNV_PRIME = 0x100000001b3
MASK64 = (1 << 64) - 1

ERRN = {"EPERM": 1, "ENOENT": 2, "EIO": 5, "EBADF": 9, "EAGAIN": 11,
        "ENOMEM": 12, "EBUSY": 16, "ENODEV": 19, "ENOSPC": 28, "EROFS": 30,
        "EPIPE": 32, "ENOTEMPTY": 39, "ECONNRESET": 104, "ETIMEDOUT": 110,
        "EINTR": 4, "EINVAL": 22, "EDQUOT": 122}
ERRN_BY_NUM = {v: k for k, v in ERRN.items()}
OPS_BITS = {"write": 1, "fsync": 2, "open": 4, "read": 8}


def fnv1a(h, data):
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & MASK64
    return h


def _num(v):
    try:
        return int(v, 0)
    except ValueError:
        return 0


def _errno(v):
    if v in ERRN:
        return ERRN[v]
    return _num(v)


def _ops(v):
    try:
        return int(v, 0)
    except ValueError:
        m = 0
        for part in v.split(","):
            if part in OPS_BITS:
                m |= OPS_BITS[part]
            elif part:
                m |= _num(part)
        return m or 15


class SeedError(ValueError):
    """A seed file that names an unknown event or unknown token is rejected (fail-closed)."""


# Tokens each event op may carry. Anything else is a parse error: silently dropping a
# token would turn "50% of calls fail" into "every call fails".
ALLOWED_TOKENS = {
    "clock.jump": ("at", "ms", "until"),
    "disk.errno": ("at", "errno", "ops", "count", "pct", "path", "until"),
    "net.loss": ("at", "pct", "until"),
    "net.delay": ("at", "ms", "until"),
    "sched.pick": ("at", "actor"),
    "proc.kill": ("at", "actor", "count", "signal", "until"),
    "proc.pause": ("at", "actor", "until"),
    "effect.": ("at", "value"),
}

SIGNALS = {"SIGHUP": 1, "SIGINT": 2, "SIGQUIT": 3, "SIGABRT": 6, "SIGKILL": 9,
           "SIGUSR1": 10, "SIGSEGV": 11, "SIGUSR2": 12, "SIGPIPE": 13, "SIGTERM": 15}
SIG_BY_NUM = {v: k for k, v in SIGNALS.items()}


def _strict_int(lineno, key, v):
    try:
        return int(v, 0)
    except ValueError:
        raise SeedError("line %d: bad value for %s: '%s'" % (lineno, key, v))


def _strict_ops(lineno, v):
    try:
        return int(v, 0) or 15
    except ValueError:
        pass
    m = 0
    for part in v.replace("+", ",").split(","):
        if not part:
            continue
        if part in OPS_BITS:
            m |= OPS_BITS[part]
        else:
            m |= _strict_int(lineno, "ops", part)
    return m or 15


class Event(dict):
    """dict subclass: canonical text and hash depend only on normalized fields."""

    def __init__(self, op, at=1, **kw):
        super().__init__(op=op, at=int(at), **kw)

    @property
    def op(self):
        return self["op"]

    @property
    def at(self):
        return self["at"]

    def _until(self):
        u = self.get("until", 0)
        return " until=%d" % u if u > 0 else ""

    def _path(self):
        return " path=%s" % self["path"] if self.get("path") else ""

    def _pct(self):
        p = self.get("pct", 0)
        return " pct=%d" % p if p > 0 else ""

    def canon(self):
        op = self.op
        if op == "clock.jump":
            return "clock.jump at=%d ms=%d%s" % (self["at"], self.get("ms", 0), self._until())
        if op == "disk.errno":
            return "disk.errno at=%d count=%d errno=%d ops=%d%s%s%s" % (
                self["at"], self.get("count", 0), self.get("errno", 0), self.get("ops", 15),
                self._path(), self._pct(), self._until())
        if op == "net.loss":
            return "net.loss at=%d pct=%d%s" % (self["at"], self.get("pct", 0), self._until())
        if op == "net.delay":
            return "net.delay at=%d ms=%d%s" % (self["at"], self.get("ms", 0), self._until())
        if op == "sched.pick":
            return "sched.pick actor=%d at=%d" % (self.get("actor", 0), self["at"])
        if op == "proc.kill":
            return "proc.kill at=%d actor=%d count=%d signal=%d%s" % (
                self["at"], self.get("actor", 0), self.get("count", 0),
                self.get("signal", 9) or 9, self._until())
        if op == "proc.pause":
            return "proc.pause at=%d actor=%d%s" % (self["at"], self.get("actor", 0), self._until())
        return "%s at=%d value=%s" % (op, self["at"], self.get("value", ""))

    def display(self):
        """seed-file line (friendly names for errno / ops / signal)."""
        op = self.op
        if op == "disk.errno":
            err = ERRN_BY_NUM.get(self.get("errno", 0), str(self.get("errno", 0)))
            ops = self.get("ops", 15)
            names = [k for k, b in OPS_BITS.items() if ops & b]
            ops_s = ",".join(names) if ops in (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15) and names else str(ops)
            return "disk.errno at=%d errno=%s ops=%s count=%d%s%s%s" % (
                self["at"], err, ops_s, self.get("count", 0), self._path(), self._pct(), self._until())
        if op == "proc.kill":
            return "proc.kill at=%d actor=%d count=%d signal=%s%s" % (
                self["at"], self.get("actor", 0), self.get("count", 0),
                SIG_BY_NUM.get(self.get("signal", 9) or 9, str(self.get("signal", 9) or 9)), self._until())
        return self.canon()

    def copy(self):
        return Event.from_dict(dict(self))

    @staticmethod
    def from_dict(d):
        e = Event(d["op"], d.get("at", 1))
        e.update(d)
        return e


class Seed:
    def __init__(self, seed=1, events=None):
        self.seed = int(seed)
        self.events = list(events or [])

    # ---- parse / write ----
    @staticmethod
    def loads(text):
        seed = 0
        seed_set = False
        events = []
        for lineno, raw in enumerate(text.splitlines(), 1):
            line = raw.strip()
            if not line:
                continue
            if line.startswith("#"):
                if not seed_set and "seed=" in line:
                    seed = _num(line.split("seed=", 1)[1].split()[0])
                    seed_set = True
                continue
            tok = line.split()
            if tok[0] == "seed":
                if len(tok) > 1:
                    seed = _num(tok[1])
                    seed_set = True
                continue
            op = tok[0]
            allowed = ALLOWED_TOKENS.get("effect." if op.startswith("effect.") else op)
            if allowed is None:
                raise SeedError("line %d: unknown event op '%s'" % (lineno, op))
            e = Event(op, at=1)
            ops = 15
            has_at = False
            for t in tok[1:]:
                if "=" not in t:
                    if op.startswith("effect."):
                        e["value"] = t
                        continue
                    raise SeedError("line %d: token '%s' is not key=value (event '%s')" % (lineno, t, op))
                k, v = t.split("=", 1)
                if k not in allowed:
                    raise SeedError("line %d: unknown token '%s' for event '%s'" % (lineno, k, op))
                if k == "at":
                    e["at"] = _strict_int(lineno, k, v)
                    has_at = True
                elif k == "ms":
                    e["ms"] = _strict_int(lineno, k, v)
                elif k == "pct":
                    p = _strict_int(lineno, k, v)
                    if p < 0 or p > 100:
                        raise SeedError("line %d: bad value for pct: '%s'" % (lineno, v))
                    e["pct"] = p
                elif k == "errno":
                    if v not in ERRN:
                        _strict_int(lineno, k, v)
                    e["errno"] = _errno(v)
                elif k == "ops":
                    ops = _strict_ops(lineno, v)
                elif k == "count":
                    e["count"] = _strict_int(lineno, k, v)
                elif k == "actor":
                    e["actor"] = _strict_int(lineno, k, v)
                elif k == "until":
                    u = _strict_int(lineno, k, v)
                    if u <= 0:
                        raise SeedError("line %d: bad value for until: '%s'" % (lineno, v))
                    e["until"] = u
                elif k == "path":
                    if not v:
                        raise SeedError("line %d: empty path filter" % lineno)
                    e["path"] = v
                elif k == "signal":
                    if v in SIGNALS:
                        e["signal"] = SIGNALS[v]
                    else:
                        sig = _strict_int(lineno, k, v)
                        if sig <= 0 or sig >= 32:
                            raise SeedError("line %d: bad value for signal: '%s'" % (lineno, v))
                        e["signal"] = sig
                elif k == "value":
                    e["value"] = v
            e["ops"] = ops
            if op.startswith("effect.") and not has_at:
                e["at"] = 0
            events.append(e)
        return Seed(seed, events)

    @staticmethod
    def load(path):
        with open(path) as f:
            return Seed.loads(f.read())

    def canonical(self):
        lines = sorted((e["at"], e.canon()) for e in self.events)
        body = "seed=%d\n" % self.seed + "".join(l + "\n" for _, l in lines)
        return body

    def hash(self):
        h = fnv1a(FNV_OFFSET, self.canonical().encode())
        return "%016x" % h

    def dumps(self):
        out = ["# detsim-seed v1 seed=%d hash=%s" % (self.seed, self.hash())]
        for _, line in sorted((e["at"], e.display()) for e in self.events):
            out.append(line)
        return "\n".join(out) + "\n"

    def save(self, path):
        with open(path, "w") as f:
            f.write(self.dumps())

    def copy(self):
        return Seed(self.seed, [e.copy() for e in self.events])

    # ---- diff ----
    def diff(self, other):
        a = sorted(e.canon() for e in self.events)
        b = sorted(e.canon() for e in other.events)
        out = []
        if self.seed != other.seed:
            out.append("seed: %d -> %d" % (self.seed, other.seed))
        i = j = 0
        while i < len(a) and j < len(b):
            if a[i] == b[j]:
                i += 1
                j += 1
            elif a[i] < b[j]:
                out.append("- " + a[i])
                i += 1
            else:
                out.append("+ " + b[j])
                j += 1
        out += ["- " + x for x in a[i:]]
        out += ["+ " + x for x in b[j:]]
        if not out:
            out.append("identical (hash %s)" % self.hash())
        return "\n".join(out)


# ---------- semantic mutation ----------
def mutate(rng, seed):
    """Mutate an event list (not bytes): edit a field, add/remove/retarget an event."""
    s = seed.copy()
    op = rng.randrange(8)
    if op == 0 or not s.events:
        kind = rng.choice(["clock.jump", "disk.errno", "net.loss", "net.delay", "sched.pick"])
        s.events.append(random_event(rng, kind))
    elif op == 1 and len(s.events) > 1:
        del s.events[rng.randrange(len(s.events))]
    elif op == 2:
        e = rng.choice(s.events)
        e["at"] = max(0, e["at"] + rng.choice([-5, -2, -1, 1, 2, 5, 10]))
    elif op == 3:
        e = rng.choice(s.events)
        if e.op == "clock.jump" or e.op == "net.delay":
            e["ms"] = max(0, e.get("ms", 0) + rng.choice([-500, -50, -10, -1, 1, 10, 50, 500]))
        elif e.op == "net.loss":
            e["pct"] = rng.choice([0, 1, 5, 10, 25, 50, 75, 100, rng.randrange(101)])
        elif e.op == "disk.errno":
            if rng.random() < 0.5:
                e["errno"] = rng.choice(list(ERRN.values()) + [0])
            else:
                e["ops"] = rng.choice([1, 2, 3, 4, 5, 6, 7, 8, 9, 12, 15])
            if rng.random() < 0.3:
                e["count"] = rng.choice([0, 1, 2, 3])
        elif e.op == "sched.pick":
            e["actor"] = rng.choice([1, 2, 3, 4])
    elif op == 4:
        e = random_event(rng, rng.choice(["clock.jump", "disk.errno", "net.loss", "net.delay", "sched.pick"]))
        s.events.insert(rng.randrange(len(s.events) + 1), e)
    elif op == 5 and len(s.events) < 24:
        s.events.append(rng.choice(s.events).copy())
    elif op == 6:
        s.seed = (s.seed ^ (1 << rng.randrange(32))) or 1
    else:
        e = rng.choice(s.events)
        if e.op == "sched.pick":
            e["actor"] = rng.choice([1, 2, 3])
    return s


def random_event(rng, kind):
    at = rng.randrange(1, 40)
    if kind == "clock.jump":
        return Event("clock.jump", at, ms=rng.choice([1, 10, 100, 1000, 5000]))
    if kind == "disk.errno":
        return Event("disk.errno", at, errno=rng.choice(list(ERRN.values())),
                     ops=rng.choice([1, 2, 4, 8, 15]), count=rng.choice([0, 1, 2]))
    if kind == "net.loss":
        return Event("net.loss", at, pct=rng.choice([1, 10, 25, 50, 100]))
    if kind == "net.delay":
        return Event("net.delay", at, ms=rng.choice([0, 1, 5]))
    return Event("sched.pick", at, actor=rng.choice([1, 2]))


def frombytes_legacy(plan_bytes):
    """Produce a seed file from a legacy 16-byte covplan plan."""
    errn = ["", "EIO", "ENOSPC", "EACCES", "EPERM", "ENXIO", "EINTR", "EBUSY",
            "EROFS", "ENOMEM", "EFBIG"]
    b = bytes(plan_bytes)
    err_idx = b[0] % len(errn)
    at = b[1]
    ops = b[2] & 15 or 15
    jump_ms = b[3] * 4
    jump_at = b[4]
    loss = b[5] % 101
    delay = b[6] // 16
    fault_at = b[7] or 1
    seed = int.from_bytes(b[8:16], "little") or 1
    s = Seed(seed)
    if err_idx:
        s.events.append(Event("disk.errno", at or fault_at, errno=ERRN.get(errn[err_idx], 0), ops=ops))
    if jump_ms and jump_at:
        s.events.append(Event("clock.jump", jump_at, ms=jump_ms))
    if loss:
        s.events.append(Event("net.loss", fault_at, pct=loss))
    if delay:
        s.events.append(Event("net.delay", fault_at, ms=delay))
    return s


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd = argv[1]
    if cmd == "hash" and len(argv) == 3:
        print(Seed.load(argv[2]).hash())
    elif cmd == "show" and len(argv) == 3:
        print(Seed.load(argv[2]).canonical(), end="")
    elif cmd == "diff" and len(argv) == 4:
        print(Seed.load(argv[2]).diff(Seed.load(argv[3])))
    elif cmd == "mutate" and len(argv) >= 4 and argv[3] == "--rng":
        s = Seed.load(argv[2])
        m = mutate(random.Random(int(argv[4])), s)
        out = argv[6] if len(argv) > 6 and argv[5] == "--out" else None
        if out:
            m.save(out)
            print(out, "hash=" + m.hash())
        else:
            print(m.dumps(), end="")
    elif cmd == "frombytes" and len(argv) == 3:
        print(frombytes_legacy(bytes.fromhex(argv[2])).dumps(), end="")
    elif cmd == "json" and len(argv) == 3:
        s = Seed.load(argv[2])
        print(json.dumps({"seed": s.seed, "hash": s.hash(), "events": [e.canon() for e in s.events]}))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv))
    except SeedError as e:
        sys.stderr.write("world-balance: %s\n" % e)
        sys.exit(2)

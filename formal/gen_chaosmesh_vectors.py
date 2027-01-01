#!/usr/bin/env python3
"""Generate and check the Chaos Mesh compiler refinement vectors (N-13).

For every case below the script writes a Chaos Mesh CR YAML, runs the real
FTLC-built `wb seed from-chaosmesh`, and records the outcome next to the
parsed-CR input record:

  * `ok`      + the canonical seed hash printed by `wb`
  * `refused` + the exact refusal message printed by `wb`

The Lean model (`formal/ChaosMesh.lean`) is checked against the table by
`formal/ChaosVectors.lean` (`checkVectors ... = true` by `native_decide`).
Run with `--check` to regenerate from `wb` and diff against the checked-in
files (CI does this after building `wb`).
"""
import argparse
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def pct(s):
    out = []
    for b in s.encode("utf-8"):
        c = chr(b)
        if b < 0x20 or c in "%":
            out.append("%%%02X" % b)
        else:
            out.append(c)
    return "".join(out)


def opt(v):
    return "-" if v is None else "=" + pct(v)


def flag(b):
    return "1" if b else "0"


def case_id(i):
    return "v%03d" % i


# ---------------------------------------------------------------------------
# case construction
# ---------------------------------------------------------------------------

def io_case(**kw):
    return dict(kind="IOChaos", **kw)


def net_case(**kw):
    return dict(kind="NetworkChaos", **kw)


def time_case(**kw):
    return dict(kind="TimeChaos", **kw)


def pod_case(**kw):
    return dict(kind="PodChaos", **kw)


def all_cases():
    cs = []

    # --- golden examples (the checked-in seed/examples/chaosmesh corpus) ---
    cs.append(io_case(action="fault", errno="5", methods=["write", "fsync"],
                      percent="100", at="10", duration="30s"))
    cs.append(io_case(action="fault", errno="5", methods=["write", "fsync"], percent="50"))
    cs.append(net_case(action="delay", delay={"latency": "90ms"}, at="4", duration="30s"))
    cs.append(net_case(action="loss", loss={"map": {"loss": "25"}}, duration="30s"))
    cs.append(time_case(timeOffset="2h45m", clockIds=["CLOCK_REALTIME"], at="12",
                        duration="30s"))
    cs.append(pod_case(action="pod-kill", gracePeriod="0", at="25"))
    cs.append(pod_case(action="pod-failure", at="6", until="12", duration="30s"))

    # --- IOChaos ---
    for act in ["latency", "attrOverride", "mistake", "invalid", ""]:
        cs.append(io_case(action=act, errno="5", methods=["write"], percent="100"))
    cs.append(io_case(errno="5", methods=["write"]))               # missing action = fault
    for err in ["0", "-1", "abc", "0x10", "010", ""]:
        cs.append(io_case(errno=err, methods=["write"], percent="100"))
    cs.append(io_case(methods=["write"], percent="100"))            # missing errno
    for meth in [["write"], ["fsync"], ["open"], ["read"],
                 ["write", "fsync", "open", "read"], ["mmap"],
                 ["write", "mmap"], [], "write"]:
        cs.append(io_case(errno="5", methods=meth, percent="100"))
    for pc in ["100", "50", "0", "101", "-1", "abc", ""]:
        cs.append(io_case(errno="5", percent=pc))
    for p in ["/data/x", "/a b", "/a\tb", "", "/x/y/z"]:
        cs.append(io_case(errno="5", path=p))
    cs.append(io_case(errno="5", duration="30s"))
    cs.append(io_case(errno="5", action="fault", percent="50", methods=["write", "open", "mmap"],
                      path="/data/p", duration="30s"))
    for at in ["0", "10", "abc", "-1", "0x10"]:
        cs.append(io_case(errno="5", at=at))
    for until in ["12", "0", "abc", "-3"]:
        cs.append(io_case(errno="5", until=until))
    for seed in ["7", "abc", "-2"]:
        cs.append(io_case(errno="5", seed=seed))

    # --- NetworkChaos ---
    for act in ["partition", "duplicate", "corrupt", "bandwidth", "invalid"]:
        cs.append(net_case(action=act, loss={"map": {"loss": "25"}},
                           delay={"latency": "90ms"}))
    cs.append(net_case(loss={"map": {"loss": "25"}}))               # missing action = delay
    for v in ["0", "25", "100", "101", "-1", "abc", ""]:
        cs.append(net_case(action="loss", loss={"map": {"loss": v}}))
    cs.append(net_case(action="loss"))                               # no loss block
    cs.append(net_case(action="loss", loss={"map": {}}))             # map, no loss field
    cs.append(net_case(action="loss", loss={"scalar": "25"}))        # scalar loss node
    cs.append(net_case(action="loss", loss={"map": {"loss": "25", "correlation": "0"}}))
    cs.append(net_case(action="loss", loss={"map": {"loss": "25", "correlation": "5"}}))
    for lat in ["90ms", "2h45m", "1.5s", "300us", "0s", "", "abc", "-5ms",
                "3000000ns", "100us", "1.5h", "+5ms"]:
        cs.append(net_case(action="delay", delay={"latency": lat}))
    cs.append(net_case(action="delay"))                              # no delay block
    cs.append(net_case(action="delay", delay={"jitter": "0ms"}))     # map, no latency
    cs.append(net_case(action="delay", delay={"latency": "90ms", "jitter": "5ms"}))
    cs.append(net_case(action="delay", delay={"latency": "90ms", "jitter": "0ms"}))
    cs.append(net_case(action="delay", delay={"latency": "90ms", "reorder": "true"}))
    cs.append(net_case(action="delay", delay={"latency": "90ms", "reorder": ""}))
    cs.append(net_case(action="delay", direction="from", delay={"latency": "90ms"}))
    cs.append(net_case(action="delay", target=True, delay={"latency": "90ms"}))
    cs.append(net_case(action="delay", duration="30s", delay={"latency": "90ms"}))
    cs.append(net_case(action="loss", at="4", loss={"map": {"loss": "100"}}))

    # --- TimeChaos ---
    for off in ["10s", "2h45m", "500ms", "0s", "", "abc", "-10s", "100us",
                "3000000ns", "1.5h", "+5s", "2h45m10ms", "1h30m"]:
        cs.append(time_case(timeOffset=off))
    cs.append(time_case())                                           # no timeOffset
    for ids in [["CLOCK_REALTIME"], ["CLOCK_REALTIME", "CLOCK_MONOTONIC"],
                ["CLOCK_BOOTTIME"], ["CLOCK_REALTIME", "CLOCK_BOOTTIME"]]:
        cs.append(time_case(timeOffset="10s", clockIds=ids))
    cs.append(time_case(timeOffset="10s", duration="30s"))
    cs.append(time_case(timeOffset="10s", at="12"))

    # --- PodChaos ---
    for act in ["pod-kill", "container-kill", "pod-failure", "invalid", ""]:
        opts = dict(action=act, at="3")
        if act == "pod-failure":
            opts["until"] = "12"
        cs.append(pod_case(**opts))
    cs.append(pod_case(at="3"))                                      # missing action
    for g in ["0", "5", "-1", "abc"]:
        cs.append(pod_case(action="pod-kill", gracePeriod=g, at="3"))
    cs.append(pod_case(action="pod-failure", at="6"))                # no until
    cs.append(pod_case(action="pod-failure", at="6", until="0"))
    cs.append(pod_case(action="pod-failure", at="6", until="abc"))
    cs.append(pod_case(action="pod-failure", at="6", until="-1"))
    cs.append(pod_case(action="pod-failure", at="6", until="12", duration="30s"))
    cs.append(pod_case(action="pod-kill", at="25", duration="30s"))

    # --- top-level shape / annotations / kinds ---
    for k in ["StressChaos", "IOChaosX", "iochaos"]:
        cs.append(dict(kind=k, at="5"))
    cs.append(dict(kind=None, at="5"))                               # no kind
    cs.append(dict(kind="IOChaos", at="5", spec=False))              # no spec
    for at in ["abc", "-1", ""]:
        cs.append(io_case(errno="5", at=at))
    cs.append(io_case(errno="5", until="abc"))
    cs.append(io_case(errno="5", seed="abc"))
    return cs


# ---------------------------------------------------------------------------
# YAML writer: emits exactly the fields present in the case dict
# ---------------------------------------------------------------------------

def q(v):
    # yaml_unquote strips one matching pair of quotes; values here never contain '"'
    return '"' + v + '"'


def write_yaml(c, path):
    lines = ["apiVersion: chaos-mesh.org/v1alpha1"]
    kind = c.get("kind")
    if kind is not None:
        lines.append("kind: " + kind)
    ann = []
    for key, name in (("at", "wb.dev/at"), ("until", "wb.dev/until"), ("seed", "wb.dev/seed")):
        if c.get(key) is not None:
            ann.append((name, c[key]))
    lines.append("metadata:")
    lines.append("  name: vtest")
    if ann:
        lines.append("  annotations:")
        for k, v in ann:
            lines.append("    " + k + ": " + q(v))
    if not c.get("spec", True):
        open(path, "w").write("\n".join(lines) + "\n")
        return
    spec = []
    k = kind
    if k == "IOChaos":
        if "action" in c:
            spec.append("  action: " + c["action"])
        if c.get("errno") is not None:
            spec.append("  errno: " + q(c["errno"]))
        if "methods" in c:
            m = c["methods"]
            if isinstance(m, list):
                spec.append("  methods: [" + ", ".join(m) + "]")
            else:
                spec.append("  methods: " + m)
        if c.get("percent") is not None:
            spec.append("  percent: " + q(c["percent"]))
        if c.get("path") is not None:
            spec.append("  path: " + q(c["path"]))
    elif k == "NetworkChaos":
        if "action" in c:
            spec.append("  action: " + c["action"])
        if "direction" in c:
            spec.append("  direction: " + c["direction"])
        if c.get("target"):
            spec.append("  target: some-pod")
        if "loss" in c:
            loss = c["loss"]
            if "map" in loss:
                spec.append("  loss:")
                if loss["map"]:
                    for kk, vv in loss["map"].items():
                        spec.append("    " + kk + ": " + q(vv))
                else:
                    spec.append("    correlation: " + q("0"))
            else:
                spec.append("  loss: " + q(loss["scalar"]))
        if "delay" in c:
            delay = c["delay"]
            spec.append("  delay:")
            if delay:
                for kk, vv in delay.items():
                    spec.append("    " + kk + ": " + q(vv))
            else:
                spec.append("    jitter: " + q("0ms"))
    elif k == "TimeChaos":
        if "timeOffset" in c:
            spec.append("  timeOffset: " + q(c["timeOffset"]))
        if "clockIds" in c:
            ids = c["clockIds"]
            if isinstance(ids, list):
                spec.append("  clockIds: [" + ", ".join(ids) + "]")
            else:
                spec.append("  clockIds: " + ids)
    elif k == "PodChaos":
        if "action" in c:
            spec.append("  action: " + c["action"])
        if c.get("gracePeriod") is not None:
            spec.append("  gracePeriod: " + q(c["gracePeriod"]))
    else:
        spec.append("  action: fault")
    if c.get("duration") is not None:
        spec.append("  duration: " + q(c["duration"]))
    if not spec:
        spec.append("  mode: one")
    lines.append("spec:")
    lines.extend(spec)
    open(path, "w").write("\n".join(lines) + "\n")


def normalize(c):
    """The parsed-CR input record the Lean model consumes."""
    kind = c.get("kind")
    kind = "" if kind is None else kind
    r = {k: None for k in (
        "ioErrno", "ioPercent", "ioPath",
        "netLoss", "netLossCorrelation", "netLatency", "netJitter",
        "netReorder", "podGracePeriod")}
    for k in ("ioAction", "netAction", "timeOffset", "podAction"):
        r[k] = ""
    r["kind"] = kind
    r["at"] = c.get("at")
    r["until"] = c.get("until")
    r["seed"] = c.get("seed")
    r["spec"] = c.get("spec", True)
    r["mode"] = c.get("mode")
    r["ioAction"] = c.get("action", "fault") if kind == "IOChaos" else "fault"
    r["ioErrno"] = c.get("errno")
    r["ioMethodsPresent"] = "methods" in c and kind == "IOChaos"
    r["ioMethodsIsList"] = isinstance(c.get("methods"), list)
    r["ioMethods"] = c["methods"] if (kind == "IOChaos" and isinstance(c.get("methods"), list)) else []
    r["ioPercent"] = c.get("percent")
    r["ioPath"] = c.get("path")
    r["netAction"] = c.get("action", "delay") if kind == "NetworkChaos" else "delay"
    loss = c.get("loss")
    if kind == "NetworkChaos" and "loss" in c:
        r["netLossPresent"] = True
        if "map" in loss:
            m = loss["map"]
            r["netLoss"] = m.get("loss") if "loss" in m else None
            r["netLossCorrelation"] = m.get("correlation")
        else:
            r["netLoss"] = None
    else:
        r["netLossPresent"] = False
    delay = c.get("delay")
    if kind == "NetworkChaos" and "delay" in c:
        r["netDelayPresent"] = True
        r["netLatency"] = delay.get("latency") if isinstance(delay, dict) else None
        r["netJitter"] = delay.get("jitter") if isinstance(delay, dict) else None
        r["netReorder"] = delay.get("reorder") if isinstance(delay, dict) else None
    else:
        r["netDelayPresent"] = False
    r["netDirection"] = c.get("direction", "to") if kind == "NetworkChaos" else "to"
    r["netTargetPresent"] = bool(c.get("target")) and kind == "NetworkChaos"
    r["timeOffset"] = c.get("timeOffset", "") if kind == "TimeChaos" else ""
    r["timeClockIdsPresent"] = "clockIds" in c and kind == "TimeChaos"
    r["timeClockIds"] = c["clockIds"] if (kind == "TimeChaos" and isinstance(c.get("clockIds"), list)) else []
    r["podAction"] = c.get("action", "pod-kill") if kind == "PodChaos" else "pod-kill"
    r["podGracePeriod"] = c.get("gracePeriod") if kind == "PodChaos" else None
    r["durationPresent"] = c.get("duration") is not None
    return r


def record(i, r, exp_kind, exp_val):
    def s(v):
        return "" if v is None else pct(str(v))
    fields = [
        case_id(i), s(r["kind"]), opt(r["at"]), opt(r["until"]), opt(r["seed"]),
        flag(r["spec"]), opt(r["mode"]),
        s(r["ioAction"]), opt(r["ioErrno"]), flag(r["ioMethodsPresent"]),
        flag(r["ioMethodsIsList"]), ",".join(pct(x) for x in r["ioMethods"]),
        opt(r["ioPercent"]), opt(r["ioPath"]),
        s(r["netAction"]), flag(r["netLossPresent"]), opt(r["netLoss"]),
        opt(r["netLossCorrelation"]), flag(r["netDelayPresent"]), opt(r["netLatency"]),
        opt(r["netJitter"]), opt(r["netReorder"]), s(r["netDirection"]),
        flag(r["netTargetPresent"]),
        s(r["timeOffset"]), flag(r["timeClockIdsPresent"]),
        ",".join(pct(x) for x in r["timeClockIds"]),
        s(r["podAction"]), opt(r["podGracePeriod"]), flag(r["durationPresent"]),
        pct(exp_kind), pct(exp_val),
    ]
    return "\t".join(fields)


def run_wb(wb, ypath):
    p = subprocess.run([wb, "seed", "from-chaosmesh", ypath],
                       capture_output=True, text=True)
    if p.returncode == 0:
        m = re.search(r"# hash=([0-9a-f]{16})", p.stdout)
        if not m:
            raise RuntimeError("no hash in wb output: " + p.stdout + p.stderr)
        return "ok", m.group(1)
    if p.returncode == 2:
        lines = [l for l in p.stderr.splitlines() if l.startswith("world-balance:")]
        if not lines:
            raise RuntimeError("no world-balance error line: " + p.stderr)
        last = lines[-1]
        if " refused: " in last:
            return "refused", last.split(" refused: ", 1)[1]
        prefix = "world-balance: " + ypath + ": "
        if last.startswith(prefix):
            return "refused", last[len(prefix):]
        raise RuntimeError("unexpected error format: " + last)
    raise RuntimeError("unexpected rc %d: %s" % (p.returncode, p.stderr))


def generate(wb):
    rows = []
    with tempfile.TemporaryDirectory() as td:
        for i, c in enumerate(all_cases()):
            ypath = os.path.join(td, case_id(i) + ".yaml")
            write_yaml(c, ypath)
            exp_kind, exp_val = run_wb(wb, ypath)
            rows.append(record(i, normalize(c), exp_kind, exp_val))
    return "\n".join(rows) + "\n"


def lean_string(s):
    out = []
    for ch in s:
        if ch == "\\":
            out.append("\\\\")
        elif ch == '"':
            out.append('\\"')
        elif ch == "\n":
            out.append("\\n")
        elif ch == "\t":
            out.append("\\t")
        else:
            out.append(ch)
    return '"' + "".join(out) + '"'


def lean_file(data):
    return (
        "import ChaosVectorCheck\n\n"
        "/-! Generated by formal/gen_chaosmesh_vectors.py — do not edit by hand.\n"
        "    Refines the Lean Chaos Mesh decision model against the real `wb seed\n"
        "    from-chaosmesh` on generated CRs (see formal/README.md, N-13). -/\n\n"
        "namespace DetsimChaos\n\n"
        "def chaosVectorsData : String :=\n  " + lean_string(data) + "\n\n"
        "theorem chaos_vectors_ok : checkVectors chaosVectorsData = true := by\n"
        "  native_decide\n\n"
        "end DetsimChaos\n"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wb", default=os.path.join(ROOT, "wb"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    if not os.path.exists(args.wb) or not os.access(args.wb, os.X_OK):
        sys.exit("wb binary not found/executable: " + args.wb)
    data = generate(args.wb)
    txt_path = os.path.join(HERE, "chaosmesh_vectors.txt")
    lean_path = os.path.join(HERE, "ChaosVectors.lean")
    if args.check:
        ok = True
        for p, want in ((txt_path, data), (lean_path, lean_file(data))):
            if not os.path.exists(p) or open(p).read() != want:
                print("MISMATCH: " + p, file=sys.stderr)
                ok = False
        if not ok:
            sys.exit(1)
        print("chaosmesh vectors: in sync with wb (%d cases)" % len(data.strip().splitlines()))
        return
    open(txt_path, "w").write(data)
    open(lean_path, "w").write(lean_file(data))
    print("wrote %s and %s (%d cases)" % (txt_path, lean_path, len(data.strip().splitlines())))


if __name__ == "__main__":
    main()

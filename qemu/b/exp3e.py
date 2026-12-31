#!/usr/bin/env python3
import json, os, socket, subprocess, time, sys

os.chdir(os.path.expanduser("~/detsim-b"))
SOCK = "/tmp/qmp-detsimb.sock"
SERIAL = "exp3c_serial.log"

BASE = [
    "qemu-system-x86_64", "-machine", "pc", "-accel", "tcg,thread=single",
    "-smp", "1", "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
    "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
    "-kernel", "vmlinuz-virt", "-initrd", "initramfs.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none",
    "-append", "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog detsim_forever",
    "-drive", "file=disk3c.qcow2,if=none,id=img-direct",
    "-drive", "driver=blkreplay,if=none,image=img-direct,id=img-blkreplay",
    "-device", "ide-hd,drive=img-blkreplay",
]

def read_serial():
    try:
        return open(SERIAL, "rb").read().decode("utf-8", "ignore")
    except FileNotFoundError:
        return ""

def hs():
    return [l for l in read_serial().splitlines() if l.startswith("H=")]

def wait_sub(sub, timeout=120):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if sub in read_serial():
            return
        time.sleep(0.02)
    raise TimeoutError(sub)

def wait_h(count, timeout=180):
    t0 = time.time()
    while time.time() - t0 < timeout:
        h = hs()
        if len(h) >= count:
            return h[count - 1]
        time.sleep(0.02)
    raise TimeoutError(f"H#{count}")

class QMP:
    def __init__(self, path):
        ok = False
        for _ in range(500):
            if os.path.exists(path):
                try:
                    self.s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    self.s.connect(path)
                    ok = True
                    break
                except OSError:
                    pass
            time.sleep(0.02)
        if not ok:
            raise RuntimeError("cannot connect qmp " + path)
        self.f = self.s.makefile("rwb")
        self.cmd("qmp_capabilities")
    def cmd(self, execute, arguments=None):
        obj = {"execute": execute}
        if arguments:
            obj["arguments"] = arguments
        self.f.write((json.dumps(obj) + "\n").encode())
        self.f.flush()
        while True:
            line = self.f.readline()
            if not line:
                raise RuntimeError("qmp closed")
            msg = json.loads(line)
            if "return" in msg:
                return msg["return"]
            if "error" in msg:
                raise RuntimeError(msg["error"])
    def hmc(self, cmdline):
        return self.cmd("human-monitor-command", {"command-line": cmdline})

def clean(keep_disk=False):
    for p in (SOCK, SERIAL):
        if os.path.exists(p):
            os.unlink(p)
    if not keep_disk:
        for p in ("r3c.log", "disk3c.qcow2"):
            if os.path.exists(p):
                os.unlink(p)

# ---------- Phase A: record, with a manual snapshot in record mode ----------
clean()
subprocess.run(["qemu-img", "create", "-f", "qcow2", "disk3c.qcow2", "64M"],
               check=True, capture_output=True)
p = subprocess.Popen(BASE + [
    "-qmp", f"unix:{SOCK},server=on,wait=off",
    "-icount", "shift=10,sleep=off,align=off,rr=record,rrfile=r3c.log,rrsnapshot=init",
    "-serial", f"file:{SERIAL}"], stdout=subprocess.DEVNULL, stderr=open("exp3c_stderr.log", "ab"))
q = QMP(SOCK)
wait_sub("PROBE_START")
time.sleep(0.3)
q.cmd("stop")
r = ""
for attempt in range(20):
    time.sleep(0.15)
    r = q.hmc("savevm s1")
    if "Error" not in str(r):
        print("RECORD savevm OK attempt", attempt, repr(r), flush=True)
        break
    if attempt in (0, 5, 19):
        print("RECORD savevm attempt", attempt, repr(r), flush=True)
    q.cmd("cont")
    time.sleep(0.05)
    q.cmd("stop")
else:
    print("RECORD savevm FAILED", flush=True)
q.cmd("cont")
h_rec = wait_h(1)
print("RECORD H", h_rec, flush=True)
time.sleep(1.0)
p.terminate()
p.wait(timeout=15)

# ---------- Phase B: reference replay (no snapshot load) ----------
def replay_run(load=None, tag="ref"):
    clean(keep_disk=True)
    p = subprocess.Popen(BASE + [
        "-S", "-qmp", f"unix:{SOCK},server=on,wait=off",
        "-icount", "shift=10,sleep=off,align=off,rr=replay,rrfile=r3c.log,rrsnapshot=init",
        "-serial", f"file:{SERIAL}"], stdout=subprocess.DEVNULL, stderr=open("exp3c_stderr.log", "ab"))
    q = QMP(SOCK)
    if load:
        rr = q.hmc(f"loadvm {load}")
        print(f"{tag} loadvm {load}:", repr(rr), flush=True)
    q.cmd("cont")
    h = wait_h(1)
    print(f"{tag} H", h, flush=True)
    try:
        q.cmd("quit")
    except Exception:
        pass
    try:
        p.wait(timeout=8)
    except Exception:
        p.terminate()
        p.wait(timeout=5)
    return h

h_ref = replay_run(None, "REF")
h_b1 = replay_run("s1", "BRANCH1")
h_b2 = replay_run("s1", "BRANCH2")
print("VERDICT record==ref:", h_rec == h_ref,
      "| branch1==branch2:", h_b1 == h_b2,
      "| all equal:", h_rec == h_ref == h_b1 == h_b2, flush=True)

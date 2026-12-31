#!/usr/bin/env python3
import json, os, socket, subprocess, time, sys

os.chdir(os.path.expanduser("~/detsim-b"))
SOCK = "/tmp/qmp-detsimb.sock"
SERIAL = "exp3_serial.log"

BASE = [
    os.environ.get("QEMU_BIN", os.path.expanduser("~/qemu-8.2.2/build/qemu-system-x86_64")), "-machine", "pc", "-accel", "tcg,thread=single",
    "-smp", "1", "-m", "512", "-display", "none", "-no-reboot", "-nodefaults",
    "-monitor", "none", "-rtc", "base=2000-01-01T00:00:00",
    "-kernel", "vmlinuz-virt", "-initrd", "initramfs.cpio.gz",
    "-cpu", "qemu64,-rdrand,-rdseed", "-net", "none",
    "-append", "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog detsim_forever",
    "-drive", "file=disk3.qcow2,if=none,id=rr",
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
        data = read_serial()
        hs = [l.rstrip("\r") for l in data.splitlines() if l.startswith("H=")]
        if len(hs) >= count and data.endswith("\n"):
            return hs[count - 1]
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
        self.s.settimeout(20)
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

def clean(keep_log=False):
    for p in (SOCK, SERIAL) + (() if keep_log else ("r3.log",)):
        if os.path.exists(p):
            os.unlink(p)

# --- record (guest stays alive via detsim_forever; quit after H)
clean()
if os.path.exists("disk3.qcow2"): os.unlink("disk3.qcow2")
subprocess.run(["qemu-img", "create", "-f", "qcow2", "disk3.qcow2", "64M"],
               check=True, capture_output=True)
p = subprocess.Popen(BASE + [
    "-qmp", f"unix:{SOCK},server=on,wait=off",
    "-icount", "shift=10,sleep=off,align=off,rr=record,rrfile=r3.log,rrsnapshot=init",
    "-serial", f"file:{SERIAL}"], stdout=subprocess.DEVNULL, stderr=open("exp3_stderr.log","ab"))
q = QMP(SOCK)
h_rec = wait_h(1)
print("RECORD", h_rec, flush=True)
time.sleep(2.0)
p.terminate()
p.wait(timeout=15)
print("record stderr:", open("exp3_stderr.log").read()[-500:], flush=True)

# --- replay with savevm/loadvm branching
clean(keep_log=True)
p = subprocess.Popen(BASE + [
    "-S", "-qmp", f"unix:{SOCK},server=on,wait=off",
    "-icount", "shift=10,sleep=off,align=off,rr=replay,rrfile=r3.log,rrsnapshot=init",
    "-serial", f"file:{SERIAL}"], stdout=subprocess.DEVNULL, stderr=open("exp3_stderr.log","ab"))
q = QMP(SOCK)
q.cmd("cont")
wait_sub("PROBE_START")
time.sleep(0.2)
q.cmd("stop")
saved = False
last = ""
for attempt in range(60):
    last = q.hmc("savevm s1")
    if "Error" not in str(last):
        saved = True
        print("SAVEVM OK attempt", attempt, repr(last), flush=True)
        break
    q.cmd("cont")
    time.sleep(0.05)
    q.cmd("stop")
if not saved:
    print("SAVEVM FAILED after retries:", repr(last), flush=True)
q.cmd("cont")
h0 = wait_h(1)
print("BRANCH0", h0, flush=True)
q.cmd("stop")
try:
    print("LOADVM:", q.hmc("loadvm s1"), flush=True)
except Exception as e:
    print("LOADVM ERR/TIMEOUT:", repr(e), flush=True)
try:
    q.cmd("cont")
except Exception as e:
    print("CONT ERR/TIMEOUT:", repr(e), flush=True)
h1 = wait_h(2)
print("BRANCH1", h1, flush=True)
q.cmd("stop")
try:
    print("LOADVM2:", q.hmc("loadvm s1"), flush=True)
except Exception as e:
    print("LOADVM2 ERR/TIMEOUT:", repr(e), flush=True)
try:
    q.cmd("cont")
except Exception as e:
    print("CONT2 ERR/TIMEOUT:", repr(e), flush=True)
h2 = wait_h(3)
print("BRANCH2", h2, flush=True)
print("VERDICT record==b0==b1==b2:", h_rec == h0 == h1 == h2, flush=True)
try:
    q.cmd("quit")
except Exception as e:
    print("quit err", e, flush=True)
try:
    p.wait(timeout=10)
except Exception:
    p.kill()

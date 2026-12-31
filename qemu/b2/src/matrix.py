import subprocess, time, sys, re, json

BASE = ["qemu-system-x86_64","-machine","pc","-accel","tcg,thread=single","-smp","1","-m","512",
        "-display","none","-no-reboot","-nodefaults","-monitor","none",
        "-rtc","base=2000-01-01T00:00:00","-kernel","vmlinuz-virt","-initrd","initrd.cpio.gz",
        "-cpu","qemu64,-rdrand,-rdseed","-net","none","-serial","stdio"]
APPEND = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- %d"

def run(extra, n=50000000, append_extra="", timeout=300, qemu=None, pre=None):
    cmd = list(qemu or BASE) + (pre or []) + ["-append", APPEND % n + append_extra] + extra
    t_start = t_end = None
    keep = {}
    lines = []
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    for raw in iter(p.stdout.readline, b''):
        s = raw.decode('utf-8','replace').rstrip('\r\n')
        lines.append(s)
        if 'BENCH_START' in s: t_start = time.monotonic()
        if 'BENCH_END' in s: t_end = time.monotonic()
        for k in ('BENCH_END','TSC ','MONO ','REAL ','BENCH_START'):
            if s.startswith(k): keep.setdefault(k.strip(), []).append(s)
    try: p.wait(timeout=timeout)
    except subprocess.TimeoutExpired: p.kill(); p.wait()
    wall = (t_end - t_start) if (t_start and t_end) else -1
    return wall, keep, p.returncode, lines

if __name__ == "__main__":
    which = sys.argv[1] if len(sys.argv) > 1 else "all"
    res = {}
    def one(label, extra, n=50000000, append_extra="", pre=None):
        w, keep, rc, lines = run(extra, n=n, append_extra=append_extra, pre=pre)
        tsc = keep.get('TSC', [''])[0]
        mono = keep.get('MONO', [''])[0]
        real = keep.get('REAL', [''])[0]
        h = keep.get('BENCH_END', [''])[0]
        print(f"{label:34s} wall={w:8.4f} rc={rc} {h} | {tsc} | {mono} | {real}", flush=True)
        res.setdefault(label, []).append(dict(wall=w, tsc=tsc, mono=mono, real=real, h=h, rc=rc))
    if which in ("all","speed"):
        for i in range(3):
            one(f"tcg_noicount#{i}", [], 50000000)
        for i in range(3):
            one(f"tcg_icount_s0#{i}", ["-icount","shift=0,sleep=off,align=off"], 50000000)
        one("tcg_noicount_nochain", ["-d","nochain"], 50000000)
        one("tcg_icount_s0_nochain", ["-d","nochain","-icount","shift=0,sleep=off,align=off"], 50000000)
    if which in ("all","shift"):
        for sh in [0,1,2,3,4,6,8,10]:
            one(f"tcg_icount_s{sh}", ["-icount",f"shift={sh},sleep=off,align=off"], 20000000)
        one("tcg_icount_auto", ["-icount","shift=auto,sleep=off,align=off"], 20000000)
    if which in ("all","rr"):
        w, keep, rc, lines = run(["-rr","record,rrfile=rr_noicount.bin"], n=1000000)
        print("rr_noicount rc=", rc, "wall=", round(w,3))
        for l in lines[-8:]:
            if 'qemu' in l.lower() or 'replay' in l.lower() or 'icount' in l.lower(): print("   ", l)
    json.dump(res, open(f"matrix_{which}.json","w"), indent=1)

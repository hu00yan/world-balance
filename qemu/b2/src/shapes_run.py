import subprocess, time
BASE = ["qemu-system-x86_64","-machine","pc","-accel","tcg,thread=single","-smp","1","-m","512",
        "-display","none","-no-reboot","-nodefaults","-monitor","none",
        "-rtc","base=2000-01-01T00:00:00","-kernel","vmlinuz-virt","-initrd","initrd_shapes.cpio.gz",
        "-cpu","qemu64,-rdrand,-rdseed","-net","none","-serial","stdio"]
def run(sh, n, extra):
    app = f"console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- {sh} {n}"
    p = subprocess.Popen(BASE + extra + ["-append", app], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    t0=t1=None; h=""
    for raw in iter(p.stdout.readline, b''):
        s=raw.decode('utf-8','replace')
        if 'BENCH_START' in s: t0=time.monotonic()
        if 'BENCH_END' in s: t1=time.monotonic(); h=s.strip()
    p.wait()
    return (t1-t0 if t0 and t1 else -1), h
for sh,n in [("tiny",200000000),("wide",10000000)]:
    for label,extra in [("tcg",[]),("icount_s0",["-icount","shift=0,sleep=off,align=off"]),("nochain",["-d","nochain"])]:
        w,h=run(sh,n,extra)
        print(f"{sh:5s} {label:10s} wall={w:.4f} {h}", flush=True)

import subprocess, time
BASE = ["qemu-system-x86_64","-machine","pc","-accel","tcg,thread=single","-smp","1","-m","512",
        "-display","none","-no-reboot","-nodefaults","-monitor","none",
        "-rtc","base=2000-01-01T00:00:00","-kernel","vmlinuz-virt","-initrd","initrd.cpio.gz",
        "-cpu","qemu64,-rdrand,-rdseed","-net","none","-serial","stdio"]
APP = "console=ttyS0 panic=-1 nokaslr random.trust_cpu=off clocksource=tsc nowatchdog rdinit=/init -- %d"
def run(extra, n=1000000):
    t=time.monotonic()
    p=subprocess.Popen(BASE+extra+["-append",APP%n],stdout=subprocess.PIPE,stderr=subprocess.DEVNULL)
    keep=[]; ts=None; te=None
    for raw in iter(p.stdout.readline,b''):
        s=raw.decode('utf-8','replace')
        if 'BENCH_START' in s: ts=time.monotonic()
        if 'BENCH_END' in s: te=time.monotonic()
        if s.startswith(('TSC ','MONO ','REAL ','BENCH_END')): keep.append(s.strip())
    p.wait(); return time.monotonic()-t, (te-ts if ts and te else -1), keep
for label, extra in [("noicount",[]),("icount_s0",["-icount","shift=0,sleep=off,align=off"]),("icount_s0_sleepon",["-icount","shift=0,sleep=on,align=off"])]:
    for i in range(2):
        wl, wb, k = run(extra, 1000000)
        print(f"boot+1M {label:18s} total_wall={wl:.3f} bench_wall={wb:.3f} {k[0] if k else ''} {k[1] if len(k)>1 else ''}")
print("--- 5x determinism icount_s0 n=50M")
seen=set()
for i in range(5):
    wl, wb, k = run(["-icount","shift=0,sleep=off,align=off"], 50000000)
    key=" | ".join(k)
    seen.add(key)
    print(f"run{i} bench_wall={wb:.4f} {key[:120]}...")
print("unique_full_outputs =", len(seen))

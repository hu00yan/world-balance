import subprocess, time, sys
cmd = sys.argv[1:]
p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
t0=t1=None; keep=[]
for raw in iter(p.stdout.readline, b''):
    s = raw.decode('utf-8','replace')
    if 'BENCH_START' in s: t0 = time.monotonic()
    if 'BENCH_END' in s: t1 = time.monotonic()
    if any(s.startswith(k) or (' '+k) in s for k in ('BENCH_START','BENCH_END','TSC ','MONO ','REAL ','work=')):
        keep.append(s.rstrip())
rc = p.wait()
print("WALL_BENCH %.4f RC %d" % ((t1-t0) if (t0 and t1) else -1, rc))
for l in keep: print(l)

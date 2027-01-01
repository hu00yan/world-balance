"""Deterministic placement probe: parent writes to a pipe; 8 children wake from
read() in the parent's syscall context. With select_task_rq_fair replaced by
return 0 for the parent's cgroup, wakes choose CPU 0.
"""
import ctypes, json, os, pathlib, subprocess, sys, time

libc = ctypes.CDLL(None)
libc.syscall.restype = ctypes.c_long


def getcpu():
    x = ctypes.c_uint()
    libc.syscall(309, ctypes.byref(x), None, None)
    return x.value


def run(*a):
    r = subprocess.run(['ebpfos', *a], capture_output=True, text=True)
    print('ebpfos', ' '.join(a), '->', r.returncode, r.stdout.strip(), r.stderr.strip(), flush=True)
    return r


def trial():
    r, w = os.pipe()
    rr, ww = os.pipe()
    kids = []
    for i in range(8):
        pid = os.fork()
        if pid == 0:
            os.close(w); os.close(rr)
            os.read(r, 1)
            c = getcpu()
            os.write(ww, ('%d\n' % c).encode())
            os._exit(0)
        kids.append(pid)
    os.close(r); os.close(ww)
    time.sleep(0.15)
    os.write(w, b'x' * 8)
    os.close(w)
    for p in kids:
        os.waitpid(p, 0)
    data = os.read(rr, 4096).decode().split()
    os.close(rr)
    hist = {}
    for c in data:
        hist[c] = hist.get(c, 0) + 1
    return hist


group = pathlib.Path('/sys/fs/cgroup/detsim-g3s')
group.mkdir(exist_ok=True)
rows = {}
rows['before'] = [trial() for _ in range(3)]
(group / 'cgroup.procs').write_text(str(os.getpid()))
pubs = []
r = run('publish', 'sched.component', '--scope', 'cgroup', '--cgroup', str(group))
if r.returncode == 0:
    pubs.append(json.loads(r.stdout)['id'])
rows['published'] = [trial() for _ in range(3)]
for pid in pubs:
    run('rollback', pid)
rows['after'] = [trial() for _ in range(3)]
print('RESULT_JSON ' + json.dumps(rows), flush=True)

"""Guest driver for the minimal eBPFOS 7.1.8 copy_table repro.

Runs inside the eBPFOS guest. Publishes sched.component (function:select_task_rq_fair)
for one cgroup, probes CPUs inside/outside it, rolls back, and prints RESULT_JSON.
"""
import ctypes
import json
import pathlib
import subprocess
import sys
import threading
import time

libc = ctypes.CDLL(None)
libc.syscall.restype = ctypes.c_long


def getcpu():
    cpu = ctypes.c_uint()
    libc.syscall(309, None, ctypes.byref(cpu), None)
    return cpu.value


def probe():
    out = []

    def work():
        seen = set()
        end = time.time() + 0.15
        while time.time() < end:
            seen.add(getcpu())
            x = 0
            for i in range(2000):
                x += i
        out.append(sorted(seen))

    ts = [threading.Thread(target=work) for _ in range(6)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    cpus = sorted({c for s in out for c in s})
    return dict(thread_cpus=out, distinct_cpus=cpus)


def worker():
    for line in sys.stdin:
        if line.strip() == 'quit':
            break
        print(json.dumps(probe()), flush=True)


if sys.argv[1:] == ['worker']:
    worker()
    raise SystemExit(0)

print('PAGING ' + subprocess.run('dmesg | grep -m1 max_arch_pfn', shell=True,
                                 capture_output=True, text=True).stdout.strip(), flush=True)
print('CMDLINE ' + pathlib.Path('/proc/cmdline').read_text().strip(), flush=True)

group = pathlib.Path('/sys/fs/cgroup/detsim-g3s')
group.mkdir(exist_ok=True)
w = subprocess.Popen([sys.executable, __file__, 'worker'], stdin=subprocess.PIPE,
                     stdout=subprocess.PIPE, text=True)
(group / 'cgroup.procs').write_text(str(w.pid))


def inside():
    w.stdin.write('x\n')
    w.stdin.flush()
    return json.loads(w.stdout.readline())


def run(*a):
    r = subprocess.run(['ebpfos', *a], capture_output=True, text=True)
    print('ebpfos', ' '.join(a), '->', r.returncode, r.stdout.strip(), r.stderr.strip(), flush=True)
    return r


rows = {}
rows['before'] = dict(inside=inside(), outside=probe())
pubs = []
r = run('publish', 'sched.component', '--scope', 'cgroup', '--cgroup', str(group))
if r.returncode == 0:
    pubs.append(json.loads(r.stdout)['id'])
rows['published'] = dict(inside=inside(), outside=probe())
for pid in pubs:
    run('rollback', pid)
rows['after'] = dict(inside=inside(), outside=probe())
print('RESULT_JSON ' + json.dumps(rows), flush=True)
open('/output/result.json', 'w').write(json.dumps(rows))
w.stdin.write('quit\n')
w.stdin.flush()
w.wait()

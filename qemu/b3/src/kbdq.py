import socket, subprocess, time, sys, os, json
log, tmo = sys.argv[1], float(sys.argv[2])
rec = sys.argv[3:]  # extra args; if "RECORD" in args we send keys
sendkeys = '--send' in sys.argv
extra = [a for a in sys.argv[3:] if a != '--send']
os.chdir(os.path.expanduser('~/detsim-b3'))
if os.path.exists(log): os.remove(log)
qmp = '/tmp/qmp-b3-%d.sock' % os.getpid()
cmd = ['qemu-system-x86_64','-machine','pc','-accel','tcg,thread=single','-smp','1','-m','512',
  '-display','none','-no-reboot','-nodefaults','-rtc','base=2000-01-01T00:00:00',
  '-kernel','vmlinuz-virt','-initrd','initrd.cpio.gz','-cpu','qemu64,-rdrand,-rdseed',
  '-append','console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=kbd',
  '-serial','file:'+log,
  '-qmp','unix:%s,server=on,wait=off' % qmp] + extra
p = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=open('/tmp/kbdq.stderr','wb'))
t0 = time.time(); sent = False
qs = None; f = None
def q(d):
    f.write((json.dumps(d)+'\n').encode()); f.flush(); return f.readline()
while time.time() - t0 < tmo:
    data = b''
    try: data = open(log,'rb').read()
    except FileNotFoundError: pass
    if sendkeys and qs is None:
        try:
            qs = socket.socket(socket.AF_UNIX); qs.connect(qmp); f = qs.makefile('rwb')
            q({"execute":"qmp_capabilities"})
        except OSError:
            qs = None
    if sendkeys and qs is not None and not sent and b'KBD_READY' in data:
        for k in ['a','b','c','d']:
            r = q({"execute":"human-monitor-command","arguments":{"command-line":"sendkey "+k}})
            print('qmp', k, r[:120])
            time.sleep(0.05)
        sent = True
    if b'INIT_DONE' in data: break
    if p.poll() is not None: break
    time.sleep(0.05)
time.sleep(0.2)
p.kill(); p.wait()
print('kbdq_done sent=%s bytes=%d' % (sent, os.path.getsize(log) if os.path.exists(log) else -1))

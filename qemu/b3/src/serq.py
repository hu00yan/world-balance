import socket, subprocess, time, sys, threading, os, random
log, inp, tmo = sys.argv[1], sys.argv[2], float(sys.argv[3])
extra = sys.argv[4:]
port = random.randint(20000, 40000)
os.chdir(os.path.expanduser('~/detsim-b3'))
if os.path.exists(log): os.remove(log)
cmd = ['qemu-system-x86_64','-machine','pc','-accel','tcg,thread=single','-smp','1','-m','512',
  '-display','none','-no-reboot','-nodefaults','-rtc','base=2000-01-01T00:00:00',
  '-kernel','vmlinuz-virt','-initrd','initrd.cpio.gz','-cpu','qemu64,-rdrand,-rdseed',
  '-append','console=ttyS0 panic=-1 nokaslr random.trust_cpu=off nowatchdog mode=serial',
  '-chardev','socket,id=c0,host=127.0.0.1,port=%d,server=on,wait=off' % port,
  '-serial','chardev:c0'] + extra
p = subprocess.Popen(cmd, stdout=open('/tmp/serq.stderr','wb'), stderr=subprocess.STDOUT)
s = None
for _ in range(100):
    try:
        s = socket.create_connection(('127.0.0.1', port), 0.2); break
    except OSError:
        time.sleep(0.05)
if s is None:
    print('no connect'); p.kill(); sys.exit(1)
s.settimeout(None)
f = open(log,'wb')
def reader():
    while True:
        try: d = s.recv(65536)
        except Exception: break
        if not d: break
        f.write(d); f.flush()
t = threading.Thread(target=reader, daemon=True); t.start()
t0 = time.time()
sent = False
while time.time() - t0 < tmo:
    try:
        data = open(log,'rb').read()
    except FileNotFoundError:
        data = b''
    if not sent and b'stty_ok' in data:
        if inp:
            s.sendall(inp.encode())
        sent = True
    if b'INIT_DONE' in data:
        break
    if p.poll() is not None:
        break
    time.sleep(0.05)
time.sleep(0.2)
p.kill(); p.wait()
print('serq_done', 'sent=',sent, 'logbytes=', os.path.getsize(log) if os.path.exists(log) else -1, 'poll=', p.poll())

import socket, sys, hashlib
port = int(sys.argv[1]) if len(sys.argv) > 1 else 11311
s = socket.create_connection(("127.0.0.1", port))
def cmd(line):
    s.sendall(line.encode())
def read_until(marker):
    buf = b""
    while marker not in buf:
        d = s.recv(65536)
        if not d: break
        buf += d
    return buf
# 100 sets of deterministic 256-byte values
for i in range(100):
    val = ("v%03d-" % i) * 52
    val = val[:256]
    cmd("set k%03d 0 0 256\r\n%s\r\n" % (i, val))
    r = read_until(b"\r\n")
    assert r.startswith(b"STORED"), r
for i in range(100):
    cmd("get k%03d\r\n" % i)
    r = read_until(b"END\r\n")
    assert b"VALUE k%03d 0 256" % i in r, r
# counters
cmd("set ctr 0 0 1\r\n0\r\n"); assert read_until(b"\r\n").startswith(b"STORED")
for i in range(20):
    cmd("incr ctr 1\r\n"); r = read_until(b"\r\n"); assert r.strip() == str(i+1).encode(), r
# delete half
for i in range(0, 100, 2):
    cmd("delete k%03d\r\n" % i); r = read_until(b"\r\n"); assert r.startswith(b"DELETED"), r
cmd("get k000 k001 k002\r\n"); r = read_until(b"END\r\n")
assert b"VALUE k001" in r and b"VALUE k000" not in r
cmd("shutdown\r\n")
# wait for the server to close the connection (shutdown consumed) so the traced
# server is quiescent before the driver's wake connect
s.settimeout(0.2)
try:
    while s.recv(1024):
        pass
except Exception:
    pass
s.close()
h = hashlib.sha256(b"ok").hexdigest()[:8]
print("CLIENT_DONE", h)

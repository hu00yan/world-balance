#!/usr/bin/env python3
"""Deterministic CPython stdlib workload for the world-balance pilot.

Exercises json, hashlib/hmac/pbkdf2, random.Random, os.urandom, socket (loopback
echo), ssl (in-memory MemoryBIO TLS 1.3 handshake + app data), multiprocessing
(fork + Pool + Pipe) and threading. Every part reduces to a sha256 hex digest;
the final line is `PY_DONE <sha256[:16]>`.

Cert/key paths are fixed (/tmp/py_wb_cert.pem, /tmp/py_wb_key.pem) so the script
does not create random temp names inside a traced run.
"""
import hashlib
import hmac
import json
import multiprocessing
import os
import random
import socket
import ssl
import sys
import threading

CERT = "/tmp/py_wb_cert.pem"
KEY = "/tmp/py_wb_key.pem"


def h(b):
    return hashlib.sha256(b).hexdigest()


def part_json():
    rnd = random.Random(1234)
    obj = {
        "n": list(range(128)),
        "vals": [round(rnd.random(), 12) for _ in range(64)],
        "nested": {"a": [{"k": i, "s": f"v{i}"} for i in range(32)], "ok": True},
        "unicode": "世界-balance-\u00e9",
    }
    blob = json.dumps(obj, sort_keys=True, ensure_ascii=False).encode("utf-8")
    back = json.loads(blob)
    assert back == obj
    return h(blob)


def part_hashlib():
    data = b"world-balance deterministic payload" * 100
    out = [
        hashlib.sha256(data).hexdigest(),
        hashlib.sha512(data).hexdigest(),
        hashlib.sha3_256(data).hexdigest(),
        hashlib.blake2b(data).hexdigest(),
        hashlib.shake_128(data).hexdigest(32),
        hashlib.pbkdf2_hmac("sha256", b"pw", b"salt", 100_000, 32).hex(),
        hmac.new(b"key", data, hashlib.sha256).hexdigest(),
    ]
    return h(",".join(out).encode())


def part_urandom():
    return h(os.urandom(64))


def part_socket():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", 12843))
    srv.listen(1)
    got = {}

    def server():
        conn, _ = srv.accept()
        with conn:
            buf = b""
            while len(buf) < 65536:
                chunk = conn.recv(65536 - len(buf))
                if not chunk:
                    break
                buf += chunk
            got["req"] = h(buf)
            conn.sendall(got["req"].encode())

    t = threading.Thread(target=server)
    t.start()
    payload = bytes((i * 31) % 251 for i in range(65536))
    with socket.create_connection(("127.0.0.1", 12843), timeout=10) as c:
        c.sendall(payload)
        reply = b""
        while len(reply) < 64:
            chunk = c.recv(64 - len(reply))
            if not chunk:
                break
            reply += chunk
    t.join()
    srv.close()
    assert reply.decode() == got["req"] == h(payload)
    return h(reply)


def _pump(a, b):
    moved = False
    data = a.read()
    if data:
        b.write(data)
        moved = True
    return moved


def part_ssl():
    cctx = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    cctx.check_hostname = False
    cctx.verify_mode = ssl.CERT_NONE
    sctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    sctx.load_cert_chain(CERT, KEY)
    cin, cout = ssl.MemoryBIO(), ssl.MemoryBIO()
    sin, sout = ssl.MemoryBIO(), ssl.MemoryBIO()
    cobj = cctx.wrap_bio(cin, cout, server_hostname="localhost")
    sobj = sctx.wrap_bio(sin, sout, server_side=True)
    for _ in range(100):
        done = True
        for _ in range(4):
            try:
                cobj.do_handshake()
            except ssl.SSLWantReadError:
                done = False
            _pump(cout, sin)
            try:
                sobj.do_handshake()
            except ssl.SSLWantReadError:
                done = False
            _pump(sout, cin)
        if done and cobj.session is not None:
            break
    cobj.write(b"ping-1")
    _pump(cout, sin)
    got1 = sobj.read(64)
    sobj.write(b"pong-" + got1)
    _pump(sout, cin)
    got2 = cobj.read(64)
    # raw TLS records are RNG-dependent; hash only the exchanged plaintext
    return h(got1 + b"|" + got2 + b"|" + cobj.cipher()[0].encode())


def _pool_work(i):
    return hashlib.sha256(f"item-{i}".encode()).hexdigest()


def _pipe_child(conn):
    data = conn.recv()
    conn.send(h(json.dumps(data, sort_keys=True).encode()))
    conn.close()


def part_mp():
    with multiprocessing.Pool(3) as pool:
        res = pool.map(_pool_work, range(16), chunksize=2)
    parent, child = multiprocessing.Pipe()
    p = multiprocessing.Process(target=_pipe_child, args=(child,))
    p.start()
    parent.send({"items": res, "n": 16})
    out = parent.recv()
    p.join()
    assert p.exitcode == 0
    return h(("".join(res) + out).encode())


def part_threads():
    payload = b"threaded-data" * 4096
    parts = [b""] * 4

    def worker(idx):
        sub = payload[idx * 1024:(idx + 1) * 1024]
        parts[idx] = hashlib.sha256(sub).hexdigest().encode()

    ts = [threading.Thread(target=worker, args=(i,)) for i in range(4)]
    for t in ts:
        t.start()
    for t in ts:
        t.join()
    return h(b"".join(parts))


def main():
    if not (os.path.exists(CERT) and os.path.exists(KEY)):
        raise SystemExit(f"missing {CERT}/{KEY} — run setup first")
    runners = {
        "json": part_json,
        "hashlib": part_hashlib,
        "urandom": part_urandom,
        "socket": part_socket,
        "ssl": part_ssl,
        "mp": part_mp,
        "threads": part_threads,
    }
    only = sys.argv[1].split(",") if len(sys.argv) > 1 else list(runners)
    parts = {k: runners[k]() for k in only}
    for k, v in parts.items():
        print(f"{k:8s} {v}")
    total = h("|".join(f"{k}={v}" for k, v in parts.items()).encode())
    print(f"PY_DONE {total[:16]}")


if __name__ == "__main__":
    main()

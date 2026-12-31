#!/usr/bin/python3
"""Load detsched.bpf.o via libbpf (ctypes), write cfg={mode,seed}, attach,
run a command, detach.  Usage: scxrun.py <obj> <mode> <seed> <cmd> [args...]"""
import ctypes
import os
import sys

lib = ctypes.CDLL("libbpf.so.1")
lib.bpf_object__open_file.restype = ctypes.c_void_p
lib.bpf_object__open_file.argtypes = [ctypes.c_char_p, ctypes.c_void_p]
lib.bpf_object__load.argtypes = [ctypes.c_void_p]
lib.bpf_object__close.argtypes = [ctypes.c_void_p]
lib.bpf_object__find_map_by_name.restype = ctypes.c_void_p
lib.bpf_object__find_map_by_name.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
lib.bpf_map__fd.argtypes = [ctypes.c_void_p]
lib.bpf_map__fd.restype = ctypes.c_int
lib.bpf_map_update_elem.argtypes = [ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint]
lib.bpf_map__attach_struct_ops.restype = ctypes.c_void_p
lib.bpf_map__attach_struct_ops.argtypes = [ctypes.c_void_p]
lib.bpf_link__destroy.argtypes = [ctypes.c_void_p]

objp, mode, seed = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
cmd = sys.argv[4:]
obj = lib.bpf_object__open_file(objp.encode(), None)
if not obj:
    print("open failed", flush=True)
    sys.exit(1)
if lib.bpf_object__load(obj) != 0:
    print("load failed", flush=True)
    sys.exit(1)

m = lib.bpf_object__find_map_by_name(obj, b"cfg")
if not m:
    print("no cfg map", flush=True)
    sys.exit(1)
fd = lib.bpf_map__fd(m)
vals = [ctypes.c_uint64(mode), ctypes.c_uint64(seed)]
for i in range(2):
    k = ctypes.c_uint(i)
    if lib.bpf_map_update_elem(fd, ctypes.byref(k), ctypes.byref(vals[i]), 0) != 0:
        print("cfg update failed", flush=True)
        sys.exit(1)

m = lib.bpf_object__find_map_by_name(obj, b"detsched_ops")
if not m:
    print("no struct_ops map", flush=True)
    sys.exit(1)
link = lib.bpf_map__attach_struct_ops(m)
if not link:
    print("attach failed", flush=True)
    sys.exit(1)
print("ATTACH mode=%d seed=%d" % (mode, seed), flush=True)

pid = os.fork()
if pid == 0:
    os.execvp(cmd[0], cmd)
os.waitpid(pid, 0)
print("DETACH", flush=True)
lib.bpf_link__destroy(link)
lib.bpf_object__close(obj)

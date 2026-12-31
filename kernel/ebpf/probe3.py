import ctypes, os, struct, errno
libc = ctypes.CDLL("libc.so.6", use_errno=True)
NR_bpf = 321
BPF_PROG_LOAD = 5
ins_bytes = struct.pack("<BBhi", 0xb7, 0, 0, 0) + struct.pack("<BBhi", 0x95, 0, 0, 0)
ins_arr = ctypes.create_string_buffer(ins_bytes, len(ins_bytes))
lic_buf = ctypes.create_string_buffer(b"GPL")
log = ctypes.create_string_buffer(65536)

class Attr(ctypes.Structure):
    _fields_ = [
        ("prog_type", ctypes.c_uint32), ("insn_cnt", ctypes.c_uint32),
        ("insns", ctypes.c_uint64), ("license", ctypes.c_uint64),
        ("log_level", ctypes.c_uint32), ("log_size", ctypes.c_uint32),
        ("log_buf", ctypes.c_uint64), ("kern_version", ctypes.c_uint32),
        ("prog_flags", ctypes.c_uint32), ("prog_name", ctypes.c_char*16),
        ("prog_ifindex", ctypes.c_uint32), ("expected_attach_type", ctypes.c_uint32),
        ("prog_btf_fd", ctypes.c_uint32), ("func_info_rec_size", ctypes.c_uint32),
        ("func_info", ctypes.c_uint64), ("func_info_cnt", ctypes.c_uint32),
        ("line_info_rec_size", ctypes.c_uint32), ("line_info", ctypes.c_uint64),
        ("line_info_cnt", ctypes.c_uint32), ("attach_btf_id", ctypes.c_uint32),
        ("attach_prog_fd", ctypes.c_uint32), ("core_relo_cnt", ctypes.c_uint32),
        ("fd_array", ctypes.c_uint64), ("core_relos", ctypes.c_uint64),
        ("core_relo_rec_size", ctypes.c_uint32), ("log_true_size", ctypes.c_uint32),
        ("prog_token_fd", ctypes.c_uint32),
    ]

def load(prog_type, name="t", expected_attach_type=0, attach_btf_id=0):
    a = Attr()
    a.prog_type = prog_type
    a.insn_cnt = 2
    a.insns = ctypes.addressof(ins_arr)
    a.license = ctypes.addressof(lic_buf)
    a.log_level = 1
    a.log_size = 65536
    a.log_buf = ctypes.addressof(log)
    a.prog_name = name.encode()[:15]
    a.expected_attach_type = expected_attach_type
    a.attach_btf_id = attach_btf_id
    log.value = b""
    r = libc.syscall(NR_bpf, BPF_PROG_LOAD, ctypes.byref(a), ctypes.sizeof(a))
    e = ctypes.get_errno()
    return r, e, log.value.decode(errors="replace")

types = {1:"SOCKET_FILTER",2:"KPROBE",3:"SCHED_CLS",5:"TRACEPOINT",6:"XDP",17:"RAW_TRACEPOINT",18:"CGROUP_SKB",26:"TRACING(fmod_ret)",28:"EXT",29:"STRUCT_OPS",30:"LSM",31:"SYSCALL"}
for t,nm in types.items():
    eats = [0] if t!=26 else [0, 26, 24, 25]
    for eat in eats:
        r,e,logtxt = load(t, name=("p%d"%t), expected_attach_type=eat)
        print(f"type={t:2d} {nm:18s} eat={eat:2d} -> ret={r} errno={e}({errno.errorcode.get(e,'')}) log={logtxt.strip()[:150]!r}")
        if r >= 0:
            os.close(r); break

BPF_RAW_TRACEPOINT_OPEN = 17
class AttrR(ctypes.Structure):
    _fields_ = [("name", ctypes.c_uint64), ("prog_fd", ctypes.c_uint32)]
r,e,logtxt = load(17, "rawtp")
if r>=0:
    for tpname in [b"sys_enter", b"sched_process_fork", b"sys_exit"]:
        nm = ctypes.create_string_buffer(tpname)
        ar = AttrR(ctypes.addressof(nm), r)
        rr = libc.syscall(NR_bpf, BPF_RAW_TRACEPOINT_OPEN, ctypes.byref(ar), ctypes.sizeof(ar))
        print(f"raw tp open {tpname.decode()}: ret={rr} errno={ctypes.get_errno()} ({errno.errorcode.get(ctypes.get_errno(),'')})")
print("test done as uid", os.getuid())

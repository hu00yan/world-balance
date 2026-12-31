#!/usr/bin/env python3
"""detsim ARM64: whitelist ktime_get_real_seconds for fmod_ret."""
import sys
root = sys.argv[1] if len(sys.argv) > 1 else "./linux-6.12.99/"
if not root.endswith("/"): root += "/"
p = root + "kernel/time/timekeeping.c"
s = open(p).read()
if "ALLOW_ERROR_INJECTION(ktime_get_real_seconds" in s:
    print("already patched")
else:
    old = "EXPORT_SYMBOL_GPL(ktime_get_real_seconds);"
    assert old in s
    s = s.replace(old, old + "\nALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO);", 1)
    open(p, "w").write(s)
    print("patched: kernel/time/timekeeping.c")

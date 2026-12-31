#!/usr/bin/env python3
"""detsim ARM64: force arm64 vDSO clock + getrandom to the syscall path."""
import sys
root = sys.argv[1] if len(sys.argv) > 1 else "/home/huyan00/arm/linux-6.12.99/"
if not root.endswith("/"): root += "/"

def patch(rel, old, new):
    p = root + rel
    s = open(p).read()
    if new in s:
        print("already patched:", rel); return
    if old not in s:
        raise SystemExit("PATTERN NOT FOUND in " + rel + ":\n" + old[:300])
    open(p, "w").write(s.replace(old, new, 1))
    print("patched:", rel)

patch("drivers/clocksource/arm_arch_timer.c",
"""#ifdef CONFIG_GENERIC_GETTIMEOFDAY
static enum vdso_clock_mode vdso_default = VDSO_CLOCKMODE_ARCHTIMER;
#else""",
"""#ifdef CONFIG_GENERIC_GETTIMEOFDAY
static enum vdso_clock_mode vdso_default = VDSO_CLOCKMODE_NONE;
#else""")

patch("arch/arm64/kernel/vdso/vgetrandom.c",
"""	if (alternative_has_cap_likely(ARM64_HAS_FPSIMD))
		return __cvdso_getrandom(buffer, len, flags, opaque_state, opaque_len);

	if (unlikely(opaque_len == ~0UL && !buffer && !len && !flags))
		return -ENOSYS;
	return getrandom_syscall(buffer, len, flags);""",
"""	(void)opaque_state; (void)opaque_len;
	return getrandom_syscall(buffer, len, flags);""")
print("DONE vdso")

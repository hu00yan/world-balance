import sys

root = "/home/boxd/detsimA/linux-6.12.99/"

def patch(path, old, new, count=1):
    p = root + path
    s = open(p).read()
    if new in s and old not in s:
        print("already patched:", path)
        return
    if old not in s:
        raise SystemExit("PATTERN NOT FOUND in " + path)
    s = s.replace(old, new, count)
    open(p, "w").write(s)
    print("patched:", path)

# 1. force x86 vDSO gettimeofday/clock_gettime onto the syscall fallback
patch("arch/x86/include/asm/vdso/gettimeofday.h",
"""static inline bool arch_vdso_clocksource_ok(const struct vdso_data *vd)
{
	return true;
}""",
"""static inline bool arch_vdso_clocksource_ok(const struct vdso_data *vd)
{
	/* detsim: never take the vDSO fast path; fall back to the syscall */
	return false;
}""")

# 2. make the vDSO time() path fall back to clock_gettime syscall as well
patch("arch/x86/entry/vdso/vclock_gettime.c",
"""__kernel_old_time_t __vdso_time(__kernel_old_time_t *t)
{
	return __cvdso_time(t);
}""",
"""__kernel_old_time_t __vdso_time(__kernel_old_time_t *t)
{
	/* detsim: route time() through the syscall so the kernel effect layer sees it */
	struct __kernel_timespec ts;
	if (clock_gettime_fallback(CLOCK_REALTIME, &ts) == 0) {
		if (t)
			*t = ts.tv_sec;
		return ts.tv_sec;
	}
	return __cvdso_time(t);
}""")

# 3. whitelist ktime_get_real_seconds for fmod_ret / error injection
p = root + "kernel/time/timekeeping.c"
s = open(p).read()
if "ALLOW_ERROR_INJECTION(ktime_get_real_seconds" not in s:
    if "#include <linux/error-injection.h>" not in s:
        idx = s.find("#include <linux/")
        s = s[:idx] + "#include <linux/error-injection.h>\n" + s[idx:]
    s = s.replace("EXPORT_SYMBOL_GPL(ktime_get_real_seconds);",
                  "EXPORT_SYMBOL_GPL(ktime_get_real_seconds);\nALLOW_ERROR_INJECTION(ktime_get_real_seconds, ERRNO);", 1)
    open(p, "w").write(s)
    print("patched: kernel/time/timekeeping.c")
else:
    print("already patched: timekeeping.c")
print("DONE")

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/random.h>
#include <asm/msr.h>

#define N 200000

static void show(const char *name, u64 dt, int n)
{
	u64 milli = dt * 1000ULL / n;

	pr_info("detrng_bech: %s %llu.%03llu cycles/op\n", name,
		milli / 1000, milli % 1000);
}

static int __init detrng_bech_init(void)
{
	u64 t0, t1, sum = 0;
	u8 buf[64];
	int i;

	for (i = 0; i < 1000; i++)
		sum += get_random_u64();
	t0 = rdtsc();
	for (i = 0; i < N; i++)
		sum += get_random_u64();
	t1 = rdtsc();
	show("get_random_u64", t1 - t0, N);

	sum = 0;
	t0 = rdtsc();
	for (i = 0; i < N; i++)
		sum += get_random_u32();
	t1 = rdtsc();
	show("get_random_u32", t1 - t0, N);

	t0 = rdtsc();
	for (i = 0; i < N; i++)
		get_random_bytes(buf, 16);
	t1 = rdtsc();
	show("get_random_bytes16", t1 - t0, N);
	pr_info("detrng_bech: tail=%02x%02x\n", buf[0], buf[1]);
	return 0;
}

static void __exit detrng_bech_exit(void) {}

module_init(detrng_bech_init);
module_exit(detrng_bech_exit);
MODULE_LICENSE("GPL");

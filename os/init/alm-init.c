/*
 * alm-init — al-am-amine-os PID 1 (stage 1).
 *
 * Freestanding aarch64: NO libc, NO Android. Raw syscalls only, so this binary
 * depends on nothing but the Linux kernel's syscall ABI. It replaces Android's
 * init entirely. Stage 1 brings up the pseudo-filesystems and proves our own
 * userland boots on the stock Nova 3e (hi6250) kernel; drawing/UI comes later,
 * once the on-device probe says whether the display is fbdev or DRM/KMS.
 *
 * Built with: clang -target aarch64-linux -nostdlib -static -ffreestanding
 * Entry point: _start (no C runtime).
 */

/* aarch64 generic syscall numbers (asm-generic/unistd.h). */
#define SYS_openat   56
#define SYS_write    64
#define SYS_close    57
#define SYS_mount    40
#define SYS_mkdirat  34
#define SYS_nanosleep 101
#define SYS_reboot   142

#define AT_FDCWD   (-100)
#define O_WRONLY   1
#define O_CREAT    0100

static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
	register long x8 asm("x8") = n;
	register long x0 asm("x0") = a;
	register long x1 asm("x1") = b;
	register long x2 asm("x2") = c;
	register long x3 asm("x3") = d;
	register long x4 asm("x4") = e;
	register long x5 asm("x5") = f;
	asm volatile("svc 0"
		     : "+r"(x0)
		     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
		     : "memory", "cc");
	return x0;
}

static unsigned slen(const char *s)
{
	unsigned n = 0;
	while (s[n])
		n++;
	return n;
}

static void kmsg(const char *s)
{
	/* /dev/kmsg appears once devtmpfs is mounted on /dev. */
	long fd = sys6(SYS_openat, AT_FDCWD, (long)"/dev/kmsg", O_WRONLY, 0, 0, 0);
	if (fd < 0)
		return;
	sys6(SYS_write, fd, (long)s, slen(s), 0, 0, 0);
	sys6(SYS_close, fd, 0, 0, 0, 0, 0);
}

static void mkdir(const char *p)
{
	sys6(SYS_mkdirat, AT_FDCWD, (long)p, 0755, 0, 0, 0);
}

static long mount(const char *src, const char *tgt, const char *fs)
{
	return sys6(SYS_mount, (long)src, (long)tgt, (long)fs, 0, 0, 0);
}

void _start(void)
{
	/* The initramfs we build already contains these mount points, but
	 * mkdir is cheap and makes the binary robust to a bare rootfs. */
	mkdir("/proc");
	mkdir("/sys");
	mkdir("/dev");

	mount("proc", "/proc", "proc");
	mount("sysfs", "/sys", "sysfs");
	mount("devtmpfs", "/dev", "devtmpfs");

	mkdir("/dev/pts");
	mount("devpts", "/dev/pts", "devpts");

	kmsg("al-am-amine-os: stage1 init alive — pseudo-filesystems mounted\n");

	/* PID 1 must never return (kernel panics if it does). Sleep forever;
	 * stage 2 (framebuffer splash + UI) will be added after the device probe. */
	for (;;) {
		long ts[2] = { 3600, 0 };	/* struct timespec { 1h, 0ns } */
		sys6(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
	}
}

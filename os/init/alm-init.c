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
#define SYS_ioctl    29
#define SYS_mmap     222
#define SYS_execve   221
#define SYS_clone    220
#define SYS_exit     93
#define SYS_nanosleep 101
#define SYS_reboot   142

#define AT_FDCWD   (-100)
#define O_WRONLY   1
#define O_RDWR     2
#define O_CREAT    0100

/* fbdev */
#define FBIOGET_VSCREENINFO 0x4600
#define PROT_RW     3	/* PROT_READ|PROT_WRITE */
#define MAP_SHARED  1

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

	/* Fork the USB adb bring-up (development channel). clone(SIGCHLD) == fork;
	 * the child (returns 0) execs /alm-usbd, the parent goes on to the UI, so an
	 * adb shell survives even if the UI crashes. */
	{
		long cpid = sys6(SYS_clone, 17 /*SIGCHLD*/, 0, 0, 0, 0, 0);
		if (cpid == 0) {
			char *av[] = { (char *)"/alm-usbd", 0 };
			char *ev[] = { 0 };
			sys6(SYS_execve, (long)"/alm-usbd", (long)av, (long)ev, 0, 0, 0);
			sys6(SYS_exit, 127, 0, 0, 0, 0, 0);
		}
	}

	/* Hand off to the animated boot UI (bionic-static arm64, reuses gfx/logo).
	 * If it is missing or fails, fall through to the solid-colour fallback. */
	{
		char *argv[] = { (char *)"/alm-splash", 0 };
		char *envp[] = { 0 };
		sys6(SYS_execve, (long)"/alm-splash", (long)argv, (long)envp, 0, 0, 0);
		kmsg("al-am-amine-os: exec /alm-splash FAILED — solid-colour fallback\n");
	}

	/* Visible proof of boot: fill the framebuffer with the brand colour.
	 * Display on this device is fbdev (/dev/fb0, confirmed by probe). */
	long fb = sys6(SYS_openat, AT_FDCWD, (long)"/dev/fb0", O_RDWR, 0, 0, 0);
	if (fb >= 0) {
		/* fb_var_screeninfo: xres@0, yres@4, bits_per_pixel@24 (u32 each). */
		unsigned info[40];
		unsigned xres = 1080, yres = 2280, bpp = 32;	/* fallbacks */
		if (sys6(SYS_ioctl, fb, FBIOGET_VSCREENINFO, (long)info, 0, 0, 0) == 0) {
			xres = info[0];
			yres = info[1];
			bpp = info[6];
		}
		unsigned bytespp = bpp / 8;
		if (bytespp == 0)
			bytespp = 4;
		unsigned long len = (unsigned long)xres * yres * bytespp;
		long map = sys6(SYS_mmap, 0, (long)len, PROT_RW, MAP_SHARED, fb, 0);
		if (map > 0) {
			kmsg("al-am-amine-os: framebuffer mapped — painting splash\n");
			/* amber 0x00FFBE00 as little-endian BGRA: B=0,G=0xBE,R=0xFF,A=0xFF */
			if (bytespp == 4) {
				unsigned *px = (unsigned *)(unsigned long)map;
				unsigned long n = (unsigned long)xres * yres;
				for (unsigned long i = 0; i < n; i++)
					px[i] = 0xFFFFBE00u;
			} else {
				/* unknown depth: write raw bytes so the change is still visible */
				unsigned char *b = (unsigned char *)(unsigned long)map;
				for (unsigned long i = 0; i < len; i++)
					b[i] = (i % 3 == 1) ? 0xBE : (i % 3 == 2) ? 0xFF : 0x00;
			}
			kmsg("al-am-amine-os: splash painted\n");
		} else {
			kmsg("al-am-amine-os: mmap /dev/fb0 FAILED\n");
		}
	} else {
		kmsg("al-am-amine-os: open /dev/fb0 FAILED\n");
	}

	/* PID 1 must never return (kernel panics if it does). Sleep forever;
	 * stage 2 (real UI, input, terminal) builds on this. */
	for (;;) {
		long ts[2] = { 3600, 0 };	/* struct timespec { 1h, 0ns } */
		sys6(SYS_nanosleep, (long)ts, 0, 0, 0, 0, 0);
	}
}

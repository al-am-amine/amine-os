/* alm-usbd: bring up a USB ADB channel on al-am-amine-os for development.
 *
 * Replicates the stock init.recovery.hi6250.usb.rc adb-only path with plain
 * libc: ConfigFS gadget g1 (idProduct 0x103A) + a FunctionFS "adb" instance,
 * then starts the stock /system/bin/adbd (dynamic; its linker + libs ship in
 * the ramdisk) and binds the UDC. Auth is handled by /adb_keys (the host's
 * public key), so adbd authorises without an on-screen prompt we cannot show.
 *
 * It also loosens /dev/input/event* to 0666 so a non-root adb shell can run
 * getevent and read /proc/bus/input/devices while we debug the touchscreen.
 *
 * Forked by alm-init before the UI, so an adb shell survives a UI crash. */
#include <dirent.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

/* ARM64 bionic's static-exe loader rejects a PT_TLS alignment < 64. */
_Thread_local char __attribute__((aligned(64), used)) alm_tls_align_pad = 1;

static int klog = -1, flog = -1;
static void L(const char *fmt, ...) {
  char b[256];
  int n = 0;
  n += snprintf(b, sizeof b, "alm-usbd: ");
  va_list ap;
  va_start(ap, fmt);
  n += vsnprintf(b + n, sizeof b - n, fmt, ap);
  va_end(ap);
  if (klog >= 0) { ssize_t w = write(klog, b, n); (void)w; }
  /* also to a tmpfs file the on-screen diagnostic can read (no adb yet) */
  if (flog >= 0) { ssize_t w = write(flog, b + 10, n - 10); (void)w; }
}

/* write a string to a sysfs/configfs attribute; log failures but continue */
static int w(const char *path, const char *val) {
  int fd = open(path, O_WRONLY);
  if (fd < 0) { L("open %s failed\n", path); return -1; }
  ssize_t n = write(fd, val, strlen(val));
  close(fd);
  if (n < 0) { L("write %s failed\n", path); return -1; }
  return 0;
}

/* first entry under /sys/class/udc is this SoC's USB device controller name */
static int udc_name(char *out, size_t cap) {
  DIR *d = opendir("/sys/class/udc");
  if (!d) return -1;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (e->d_name[0] == '.') continue;
    snprintf(out, cap, "%s", e->d_name);
    closedir(d);
    return 0;
  }
  closedir(d);
  return -1;
}

/* debug-only: open the touch nodes to a non-root adb shell for getevent.
 * Gated by /res/almdbg so release images never widen these permissions. */
static void loosen_input(void) {
  if (access("/res/almdbg", F_OK) != 0) return;
  DIR *d = opendir("/dev/input");
  if (!d) { L("/dev/input MISSING\n"); return; }
  struct dirent *e;
  int n = 0;
  while ((e = readdir(d))) {
    if (strncmp(e->d_name, "event", 5)) continue;
    char p[64];
    snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
    chmod(p, 0666);
    n++;
  }
  closedir(d);
  L("/dev/input loosened, %d event nodes\n", n);
}

#define G "/config/usb_gadget/g1"

int main(void) {
  klog = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
  flog = open("/dev/usbd.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
  umask(0);

  /* 1. configfs */
  mkdir("/config", 0755);
  if (mount("none", "/config", "configfs", 0, 0) && access(G, F_OK)) L("mount configfs failed\n");

  /* 2. gadget skeleton (adb-only) */
  mkdir(G, 0770);
  w(G "/bcdDevice", "0x0299");
  w(G "/bDeviceClass", "0");
  w(G "/bDeviceSubClass", "0");
  w(G "/bDeviceProtocol", "0");
  mkdir(G "/strings/0x409", 0770);
  w(G "/strings/0x409/serialnumber", "amineos0001");
  w(G "/strings/0x409/manufacturer", "al-am-amine");
  w(G "/strings/0x409/product", "al-am-amine-os");
  mkdir(G "/configs/b.1", 0770);
  w(G "/configs/b.1/MaxPower", "0x1f4");
  w(G "/configs/b.1/bmAttributes", "0xc0");
  mkdir(G "/configs/b.1/strings/0x409", 0770);
  w(G "/configs/b.1/strings/0x409/configuration", "adb");
  mkdir(G "/functions/ffs.adb", 0770);

  /* 3. FunctionFS instance "adb" */
  mkdir("/dev/usb-ffs", 0770);
  mkdir("/dev/usb-ffs/adb", 0770);
  if (mount("adb", "/dev/usb-ffs/adb", "functionfs", 0, "uid=2000,gid=2000"))
    L("mount functionfs failed\n");

  /* 4. identity, unbound */
  w(G "/UDC", "none");
  w(G "/idVendor", "0x12d1");
  w(G "/idProduct", "0x103A");

  /* 5. start adbd: it opens ep0 on the ffs mount and writes the descriptors,
   *    which makes ep1/ep2 appear. Runs as our (root) child. */
  pid_t pid = fork();
  if (pid == 0) {
    char *av[] = {(char *)"/system/bin/adbd", 0};
    char *ev[] = {0};
    execve("/system/bin/adbd", av, ev);
    _exit(127);
  }
  L("adbd pid %d\n", (int)pid);

  /* 6. wait for adbd to populate ep1, then link the function and bind the UDC */
  for (int i = 0; i < 100; i++) { /* up to ~5 s */
    if (access("/dev/usb-ffs/adb/ep1", F_OK) == 0) break;
    usleep(50000);
  }
  symlink(G "/functions/ffs.adb", G "/configs/b.1/f1");
  char udc[64] = {0};
  if (udc_name(udc, sizeof udc) == 0) {
    L("binding UDC %s\n", udc);
    w(G "/UDC", udc);
  } else {
    L("no UDC under /sys/class/udc\n");
  }

  loosen_input();
  L("ready\n");

  /* keep adbd alive: restart it if it dies */
  for (;;) {
    int st;
    pid_t g = wait(&st);
    if (g == pid) {
      L("adbd exited, restarting\n");
      pid = fork();
      if (pid == 0) {
        char *av[] = {(char *)"/system/bin/adbd", 0};
        char *ev[] = {0};
        execve("/system/bin/adbd", av, ev);
        _exit(127);
      }
    }
    usleep(200000);
  }
}

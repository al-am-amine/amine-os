#include "power.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef CLOCK_BOOTTIME
#define CLOCK_BOOTTIME 7
#endif

static int wr(const char *p, const char *v) {
  int f = open(p, O_WRONLY);
  if (f < 0) return -1;
  int r = write(f, v, strlen(v)) < 0 ? -1 : 0;
  close(f);
  return r;
}

/* A read of wait_for_fb_sleep / wait_for_fb_wake blocks in the kernel until
 * that state is reached; reading wait_for_fb_wake also tells the kernel that
 * we stopped drawing, so early suspend need not wait out its 1 s timeout. */
static int rd_block(const char *p) {
  int f = open(p, O_RDONLY);
  if (f < 0) return -1;
  char b[16];
  ssize_t n;
  do n = read(f, b, sizeof b); while (n < 0 && errno == EINTR);
  close(f);
  return n < 0 ? -1 : 0;
}

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t c = PTHREAD_COND_INITIALIZER;
static int awake = 1, asleep, fb_sync;

static void *fb_thread(void *arg) {
  (void)arg;
  for (;;) {
    if (rd_block("/sys/power/wait_for_fb_sleep") || rd_block("/sys/power/wait_for_fb_wake")) {
      pthread_mutex_lock(&m); /* the handshake broke: stop relying on it */
      fb_sync = 0;
      awake = 1;
      pthread_cond_broadcast(&c);
      pthread_mutex_unlock(&m);
      return 0;
    }
    pthread_mutex_lock(&m);
    awake = 1;
    pthread_cond_broadcast(&c);
    pthread_mutex_unlock(&m);
  }
}

void pw_init(void) {
  wr("/sys/power/state", "on"); /* a restarted shell must never find the panel asleep */
  if (access("/sys/power/wait_for_fb_wake", R_OK) == 0) {
    pthread_t t;
    fb_sync = pthread_create(&t, 0, fb_thread, 0) == 0;
    if (fb_sync) pthread_detach(t);
  }
}

void pw_sleep(void) {
  if (asleep) return;
  pthread_mutex_lock(&m);
  awake = 0;
  pthread_mutex_unlock(&m);
  if (wr("/sys/power/state", "mem") == 0) asleep = 1;
  else awake = 1;
}

void pw_wake(void) {
  if (!asleep) return;
  asleep = 0;
  wr("/sys/power/state", "on");
  pthread_mutex_lock(&m);
  if (fb_sync) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_nsec += 500000000;
    ts.tv_sec += 1 + ts.tv_nsec / 1000000000;
    ts.tv_nsec %= 1000000000;
    while (!awake)
      if (pthread_cond_timedwait(&c, &m, &ts) == ETIMEDOUT) break;
  }
  awake = 1;
  pthread_mutex_unlock(&m);
}

int pw_asleep(void) { return asleep; }

void pw_hold(const char *name, int on) { wr(on ? "/sys/power/wake_lock" : "/sys/power/wake_unlock", name); }

static uint64_t mono_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t); /* stops while suspended */
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int pw_deep_pct(void) {
  uint64_t b = boot_ms(), m = mono_ms();
  return b > m && b ? (int)((b - m) * 100 / b) : 0;
}

/* The discharge count starts at the first reading without a charger (the
 * shell only reads while the screen is on, so at worst one wake late). */
static struct { int on, cap0; uint64_t b0, m0; } dis;

void pw_battery(int cap, int charging) {
  if (charging || cap < 0) { dis.on = 0; return; }
  if (!dis.on) { dis.on = 1; dis.cap0 = cap; dis.b0 = boot_ms(); dis.m0 = mono_ms(); }
}

int pw_discharge(int cap, int *used, uint64_t *for_ms, int *asleep_pct) {
  if (!dis.on || cap < 0) return 0;
  uint64_t b = boot_ms() - dis.b0, m = mono_ms() - dis.m0;
  *used = dis.cap0 - cap;
  *for_ms = b;
  *asleep_pct = b > m && b ? (int)((b - m) * 100 / b) : 0;
  return 1;
}

uint64_t boot_ms(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_BOOTTIME, &t)) clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

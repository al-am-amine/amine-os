/* Motion lock. The BMA250 accelerometer (event0, ~1024 = 1 g) runs only while
 * the phone is unlocked with the screen on. A thread reads it at 20 Hz:
 *   free fall: total acceleration under 0.35 g for 150 ms (a drop of ~11 cm)
 *   snatch / running: 6 jolts over 1.9 g within 4 s
 * and wakes the UI through a pipe so it can lock at once. */
#include "motion.h"

#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "ui.h"

#define SYS "/sys/class/input/input0/"
static int fd = -1, pfd[2] = {-1, -1}, want, running, fired;
static const char *reason = "";
static pthread_mutex_t mm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mc = PTHREAD_COND_INITIALIZER;

static void put(const char *f, const char *v) {
  int d = open(f, O_WRONLY);
  if (d >= 0) { write(d, v, strlen(v)); close(d); }
}

static uint64_t ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void fire(const char *why) {
  pthread_mutex_lock(&mm);
  if (!fired) { fired = 1; reason = why; }
  pthread_mutex_unlock(&mm);
  char b = 1;
  write(pfd[1], &b, 1);
}

static void *worker(void *a) {
  (void)a;
  int ax = 0, ay = 0, az = 1024, low = 0, npk = 0, above = 0;
  uint64_t pk[8] = {0};
  for (;;) {
    pthread_mutex_lock(&mm);
    while (!want) pthread_cond_wait(&mc, &mm);
    pthread_mutex_unlock(&mm);
    if (fd < 0) {
      put(SYS "poll_delay", "50");
      put(SYS "enable", "1");
      fd = open("/dev/input/event0", O_RDONLY);
      low = npk = above = 0;
      if (fd < 0) { sleep(2); continue; }
    }
    struct input_event ev[16];
    ssize_t n = read(fd, ev, sizeof ev);
    if (!want) { /* switched off while we waited */
      close(fd); fd = -1;
      put(SYS "enable", "0");
      continue;
    }
    if (n <= 0) continue;
    for (int i = 0; i < (int)(n / sizeof ev[0]); i++) {
      if (ev[i].type == EV_ABS) {
        if (ev[i].code == ABS_X) ax = ev[i].value;
        else if (ev[i].code == ABS_Y) ay = ev[i].value;
        else if (ev[i].code == ABS_Z) az = ev[i].value;
      } else if (ev[i].type == EV_SYN) {
        float g = sqrtf((float)ax * ax + (float)ay * ay + (float)az * az) / 1024.0f;
        /* free fall */
        low = g < 0.35f ? low + 1 : 0;
        if (low >= 3) { fire("fall"); low = 0; }
        /* jolts: count the rising edge of each one over 1.9 g */
        if (g > 1.9f && !above) {
          above = 1;
          uint64_t t = ms();
          memmove(pk + 1, pk, sizeof pk - sizeof pk[0]);
          pk[0] = t;
          if (npk < 8) npk++;
          if (npk >= 6 && t - pk[5] < 4000) { fire("snatch"); npk = 0; }
        } else if (g < 1.4f) above = 0;
      }
    }
  }
  return 0;
}

void motion_enable(int on) {
  if (!running) {
    if (pipe(pfd)) return;
    fcntl(pfd[0], F_SETFL, O_NONBLOCK);
    ui_watch_fd(pfd[0], 1);
    pthread_t t;
    pthread_create(&t, 0, worker, 0);
    pthread_detach(t);
    running = 1;
  }
  pthread_mutex_lock(&mm);
  if (want != on) { want = on; pthread_cond_signal(&mc); }
  pthread_mutex_unlock(&mm);
  /* the worker sits in read(); with the sensor off no events come, so poke it */
  if (!on) put(SYS "enable", "0");
}

int motion_fired(void) {
  char b[16];
  while (pfd[0] >= 0 && read(pfd[0], b, sizeof b) > 0) {}
  pthread_mutex_lock(&mm);
  int f = fired;
  fired = 0;
  pthread_mutex_unlock(&mm);
  return f;
}

const char *motion_reason(void) { return reason; }

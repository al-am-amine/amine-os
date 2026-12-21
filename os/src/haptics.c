#include "haptics.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "settings.h"

#define VIB "/sys/class/timed_output/vibrator/enable"

/* Each pattern is a run of on/off millisecond steps (on, off, on, ...). The
 * vibrator takes one duration at a time, so a worker thread plays the steps
 * with a sleep between them; the UI thread never waits. */
static const short P[][6] = {
    [HAP_TICK]    = {6, 0},
    [HAP_TAP]     = {13, 0},
    [HAP_TOGGLE]  = {20, 0},
    [HAP_LONG]    = {26, 0},
    [HAP_CONFIRM] = {14, 36, 22, 0},    /* light, pause, firmer: "done" */
    [HAP_ERROR]   = {34, 70, 34, 70, 34, 0}, /* three buzzes: "no" */
    [HAP_BOUND]   = {9, 0},
};

static int vib_fd = -2; /* -2 unchecked, -1 absent */
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int q_pat = -1;        /* one slot: a newer request supersedes a queued one */
static int started;
static uint64_t last_ms;      /* for rate-limiting light ticks */

static uint64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void buzz(int ms) {
  if (vib_fd < 0) return;
  char b[8];
  int n = snprintf(b, sizeof b, "%d", ms);
  if (write(vib_fd, b, n) < 0) {}
}

static void *worker(void *a) {
  (void)a;
  for (;;) {
    pthread_mutex_lock(&m);
    while (q_pat < 0) pthread_cond_wait(&cv, &m);
    int pat = q_pat;
    q_pat = -1;
    pthread_mutex_unlock(&m);
    const short *s = P[pat];
    for (int i = 0; s[i]; i++) {
      if (i & 1) { /* an off step: wait out the gap, break if a new pattern arrives */
        struct timespec ts = {s[i] / 1000, (long)(s[i] % 1000) * 1000000};
        nanosleep(&ts, 0);
        pthread_mutex_lock(&m);
        int pre = q_pat >= 0;
        pthread_mutex_unlock(&m);
        if (pre) break;
      } else {
        buzz(s[i]);
        struct timespec ts = {s[i] / 1000, (long)(s[i] % 1000) * 1000000};
        nanosleep(&ts, 0); /* let the motor finish before the next step */
      }
    }
  }
  return 0;
}

int hap_present(void) {
  if (vib_fd == -2) vib_fd = open(VIB, O_WRONLY | O_CLOEXEC);
  return vib_fd >= 0;
}

void hap(int pattern) {
  if (!S.haptic || pattern < 0 || pattern > HAP_BOUND) return;
  if (!hap_present()) return;
  /* the lightest feedback fires often (scrolling a list, sweeping a slider);
   * drop one that treads on the last so it never becomes a steady hum */
  uint64_t t = now_ms();
  if ((pattern == HAP_TICK || pattern == HAP_BOUND) && t - last_ms < 40) return;
  last_ms = t;
  pthread_mutex_lock(&m);
  if (!started) {
    pthread_t th;
    if (pthread_create(&th, 0, worker, 0) == 0) { pthread_detach(th); started = 1; }
  }
  /* a firmer pattern wins over a pending light tick; two lights don't stack */
  if (q_pat < 0 || pattern > q_pat) q_pat = pattern;
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&m);
}

#include "settings.h"

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#define PATH "/data/alm/settings.conf"

settings_t S = {150, 60, 0, 1, 2, 0, 0, 1, 0, 1, 1, 5, 0, 1, 0, 1, "AL-AM-AMINE", "", ""};

static struct { const char *k; int *v, lo, hi; } F[] = {
    {"brightness", &S.brightness, 8, 255},  {"screen_off_s", &S.screen_off_s, 10, 1800},
    {"lock_after_s", &S.lock_after_s, 0, 3600}, {"adb", &S.adb, 0, 1}, {"motion", &S.haptic_anim, 0, 2},
    {"wifi", &S.wifi, 0, 1}, {"wifi_mode", &S.wifi_mode, 0, 1}, {"bt", &S.bt, 0, 1},
    {"bt_visible", &S.bt_visible, 0, 1}, {"term_kali", &S.term_kali, 0, 1}, {"lang", &S.lang, 0, 1},
    {"guard", &S.guard, 0, 1}, {"guard_tries", &S.guard_tries, 3, 10}, {"usb_lock", &S.usb_lock, 0, 1}, {"motion_lock", &S.motion_lock, 0, 1},
    {"haptic", &S.haptic, 0, 1},
};

void settings_load(void) {
  FILE *f = fopen(PATH, "r");
  if (!f) return;
  char line[320];
  while (fgets(line, sizeof line, f)) {
    char *eq = strchr(line, '=');
    if (!eq) continue;
    *eq = 0;
    char *val = eq + 1;
    val[strcspn(val, "\n")] = 0;
    if (!strcmp(line, "ap_ssid")) { snprintf(S.ap_ssid, sizeof S.ap_ssid, "%s", val); continue; }
    if (!strcmp(line, "ap_psk")) { snprintf(S.ap_psk, sizeof S.ap_psk, "%s", val); continue; }
    if (!strcmp(line, "alert_to")) { snprintf(S.alert_to, sizeof S.alert_to, "%s", val); continue; }
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++)
      if (!strcmp(line, F[i].k)) {
        int v = atoi(eq + 1);
        *F[i].v = v < F[i].lo ? F[i].lo : v > F[i].hi ? F[i].hi : v;
      }
  }
  fclose(f);
}

/* Saving never blocks the UI: the text is built here, a writer thread does
 * the (possibly slow) fsync + atomic rename. Newer saves supersede older ones. */
static pthread_mutex_t sm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sc = PTHREAD_COND_INITIALIZER;
static char pending[1024];
static int have_pending, writer_started;

static void *writer(void *a) {
  (void)a;
  char buf[1024];
  for (;;) {
    pthread_mutex_lock(&sm);
    while (!have_pending) pthread_cond_wait(&sc, &sm);
    memcpy(buf, pending, sizeof buf);
    have_pending = 0;
    pthread_mutex_unlock(&sm);
    int fd = open(PATH ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) continue;
    size_t n = strlen(buf);
    int ok = write(fd, buf, n) == (ssize_t)n;
    fsync(fd);
    close(fd);
    if (ok) rename(PATH ".tmp", PATH); /* bionic rename() needs renameat2 (kernel 3.0 lacks it) */
    memset(buf, 0, sizeof buf);                     /* held the hotspot password */
  }
  return 0;
}

void settings_save(void) {
  char buf[1024];
  int k = 0;
  for (size_t i = 0; i < sizeof F / sizeof F[0]; i++) k += snprintf(buf + k, sizeof buf - k, "%s=%d\n", F[i].k, *F[i].v);
  snprintf(buf + k, sizeof buf - k, "ap_ssid=%s\nap_psk=%s\nalert_to=%s\n", S.ap_ssid, S.ap_psk, S.alert_to);
  pthread_mutex_lock(&sm);
  memcpy(pending, buf, sizeof pending);
  have_pending = 1;
  if (!writer_started) {
    pthread_t t;
    pthread_create(&t, 0, writer, 0);
    pthread_detach(t);
    writer_started = 1;
  }
  pthread_cond_signal(&sc);
  pthread_mutex_unlock(&sm);
  memset(buf, 0, sizeof buf);
}

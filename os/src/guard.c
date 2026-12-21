/* AL-AM-AMINE Guard.
 * Every intrusion event is appended to /data/alm/guard/events.log and queued
 * as an alert. A background thread delivers queued alerts to the owner's
 * address (S.alert_to) whenever the phone has internet, retrying until it
 * works. Delivery uses curl from the Kali root (certificate-checked TLS), run
 * with execv: nothing user-controlled ever reaches a shell.
 *   alert_to = https://ntfy.sh/<secret-topic>   (or any webhook URL: POST body = text)
 *   alert_to = tg:<bot token>:<chat id>        (Telegram bot message) */
#include "guard.h"
#include "i18n.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "settings.h"
#include "wifi.h"

#define GDIR "/data/alm/guard"
#define LOGF GDIR "/events.log"
#define QDIR GDIR "/queue"
#define SEENF GDIR "/seen"

static pthread_mutex_t gm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gc = PTHREAD_COND_INITIALIZER;
static char status_s[96];
static int started, kick;

static void set_status(const char *s) {
  pthread_mutex_lock(&gm);
  snprintf(status_s, sizeof status_s, "%s", s);
  pthread_mutex_unlock(&gm);
}

const char *guard_status(void) { return status_s; }

static long long seen_at(void) {
  long long t = 0;
  FILE *f = fopen(SEENF, "r");
  if (f) { fscanf(f, "%lld", &t); fclose(f); }
  return t;
}

static int count_events(long long after) {
  FILE *f = fopen(LOGF, "r");
  if (!f) return 0;
  char line[256];
  int n = 0;
  while (fgets(line, sizeof line, f)) if (atoll(line) > after) n++;
  fclose(f);
  return n;
}

int guard_unseen(void) { return count_events(seen_at()); }
int guard_total(void) { return count_events(0); }

void guard_seen(void) {
  FILE *f = fopen(SEENF, "w");
  if (f) { fprintf(f, "%lld\n", (long long)time(0)); fclose(f); }
}

int guard_queued(void) {
  DIR *d = opendir(QDIR);
  if (!d) return 0;
  int n = 0;
  struct dirent *e;
  while ((e = readdir(d))) if (e->d_name[0] != '.') n++;
  closedir(d);
  return n;
}

void guard_event(const char *what_in) {
  char what[128];
  snprintf(what, sizeof what, "%s", what_in);
  what[strcspn(what, "\r\n")] = 0; /* one line per event */
  mkdir(GDIR, 0700);
  mkdir(QDIR, 0700);
  long long now = time(0);
  int fd = open(LOGF, O_WRONLY | O_CREAT | O_APPEND, 0600);
  if (fd >= 0) {
    char line[200];
    int n = snprintf(line, sizeof line, "%lld %s\n", now, what);
    write(fd, line, n);
    fsync(fd);
    close(fd);
  }
  static int seq;
  char q[96];
  snprintf(q, sizeof q, QDIR "/%lld-%03d", now, seq++ % 1000);
  FILE *f = fopen(q, "w");
  if (f) { fprintf(f, "%lld %s\n", now, what); fclose(f); chmod(q, 0600); }
  pthread_mutex_lock(&gm);
  kick = 1;
  pthread_cond_signal(&gc);
  pthread_mutex_unlock(&gm);
}

void guard_test(void) { guard_event("test alert from Settings"); }

/* ------------------------------------------------------------ delivery */

static char kali_root[128];

static int find_kali(void) {
  FILE *f = fopen("/data/alm/kali.where", "r");
  kali_root[0] = 0;
  if (f) {
    if (fgets(kali_root, sizeof kali_root, f)) kali_root[strcspn(kali_root, "\n")] = 0;
    fclose(f);
  }
  /* "img:/path" means a loop image mounted at /data/alm/kali-mnt */
  if (!strncmp(kali_root, "img:", 4)) snprintf(kali_root, sizeof kali_root, "/data/alm/kali-mnt");
  char p[160];
  snprintf(p, sizeof p, "%s/usr/bin/curl", kali_root);
  return kali_root[0] && access(p, X_OK) == 0;
}

/* run curl inside Kali with argv (no shell); capture stdout; returns exit code */
static int curl_run(char *const args[], char *out, int cap) {
  char *argv[32];
  int n = 0;
  argv[n++] = "sh";
  argv[n++] = "/data/alm/bin/kali";
  argv[n++] = "/usr/bin/curl";
  for (int i = 0; args[i] && n < 31; i++) argv[n++] = args[i];
  argv[n] = 0;
  int pfd[2];
  if (pipe(pfd)) return -1;
  pid_t pid = fork();
  if (pid < 0) { close(pfd[0]); close(pfd[1]); return -1; }
  if (pid == 0) {
    dup2(pfd[1], 1);
    int nul = open("/dev/null", O_WRONLY);
    if (nul >= 0) dup2(nul, 2);
    close(pfd[0]);
    close(pfd[1]);
    execv("/system/bin/sh", argv);
    _exit(127);
  }
  close(pfd[1]);
  int got = 0;
  if (out && cap > 0) out[0] = 0;
  char buf[256];
  ssize_t r;
  while ((r = read(pfd[0], buf, sizeof buf)) > 0)
    if (out && got < cap - 1) {
      int k = r < cap - 1 - got ? (int)r : cap - 1 - got;
      memcpy(out + got, buf, k);
      got += k;
      out[got] = 0;
    }
  close(pfd[0]);
  int st = 0;
  while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static void build_message(const char *qline, char *msg, int cap) {
  long long t = atoll(qline);
  char ev[160];
  const char *sp = strchr(qline, ' ');
  snprintf(ev, sizeof ev, "%s", sp ? sp + 1 : "event");
  ev[strcspn(ev, "\r\n")] = 0;
  const char *what = ev;
  char when[64];
  time_t tt = (time_t)t;
  struct tm tm;
  localtime_r(&tt, &tm);
  strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
  char ip[64] = "";
  char *ipargs[] = {"-fsS", "-m", "12", "https://api.ipify.org", 0};
  curl_run(ipargs, ip, sizeof ip);
  ip[strcspn(ip, "\r\n")] = 0;
  char state[32], ssid[33] = "";
  wifi_status(state, sizeof state, ssid, sizeof ssid);
  wifi_net_t nets[24];
  int n = wifi_scan_results(nets, 24);
  int k = snprintf(msg, cap,
                   "AL-AM-AMINE security alert\n"
                   "Event: %s\n"
                   "Time: %s\n"
                   "Public IP: %s\n"
                   "Wi-Fi in use: %s\n"
                   "Intrusions logged: %d\n"
                   "Nearby networks (for location):\n",
                   what, when, ip[0] ? ip : "unknown", ssid[0] ? ssid : "-", guard_total());
  for (int i = 0; i < n && i < 8 && k < cap - 80; i++)
    k += snprintf(msg + k, cap - k, "  %s  %d dBm  %s\n", nets[i].bssid, nets[i].level, nets[i].ssid);
}

/* A file in Kali's /tmp, which anyone in Kali may write to: made fresh, never through a
 * link someone left at that name (root follows links), readable by root only. */
static int put_private(const char *path, const char *text) {
  unlink(path);
  int f = open(path, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (f < 0) return -1;
  size_t n = strlen(text);
  int ok = write(f, text, n) == (ssize_t)n;
  close(f);
  if (!ok) unlink(path);
  return ok ? 0 : -1;
}

/* curl reads the address from a config file: a bot token or a secret topic in its
 * arguments would be readable by every process (ps, /proc/<pid>/cmdline) */
static int curl_url(const char *url, char *const pre[], const char *cfg_path) {
  char cfg[400];
  snprintf(cfg, sizeof cfg, "url = \"%s\"\n", url);
  if (strchr(url, '"') || strchr(url, '\\') || strchr(url, '\n') || put_private(cfg_path, cfg)) return -2;
  char *a[24];
  int n = 0;
  for (int i = 0; pre[i] && n < 20; i++) a[n++] = pre[i];
  a[n++] = "-K";
  a[n++] = "/tmp/alm-alert.cfg";
  a[n] = 0;
  int rc = curl_run(a, 0, 0);
  unlink(cfg_path);
  return rc;
}

static int deliver(const char *msg) {
  /* the text goes through a file inside the Kali root, never on a command line */
  char path[200], cfgp[200];
  snprintf(path, sizeof path, "%s/tmp/alm-alert.txt", kali_root);
  snprintf(cfgp, sizeof cfgp, "%s/tmp/alm-alert.cfg", kali_root);
  if (put_private(path, msg)) return -1;
  int rc;
  char to[sizeof S.alert_to];
  snprintf(to, sizeof to, "%s", S.alert_to);
  if (!strncmp(to, "tg:", 3)) {
    char *last = strrchr(to + 3, ':'); /* the bot token itself contains a colon */
    if (!last || last == to + 3) { unlink(path); return -2; }
    *last = 0;
    char url[300], chat[80];
    snprintf(url, sizeof url, "https://api.telegram.org/bot%s/sendMessage", to + 3);
    snprintf(chat, sizeof chat, "chat_id=%s", last + 1);
    char *a[] = {"-fsS", "-m", "25", "--data-urlencode", chat, "--data-urlencode", "text@/tmp/alm-alert.txt", 0};
    rc = curl_url(url, a, cfgp);
  } else if (!strncmp(to, "https://", 8) || !strncmp(to, "http://", 7)) {
    char *a[] = {"-fsS", "-m", "25", "-H", "Title: AL-AM-AMINE security alert", "-H", "Priority: urgent", "-H",
                 "Tags: rotating_light", "--data-binary", "@/tmp/alm-alert.txt", 0};
    rc = curl_url(to, a, cfgp);
  } else {
    rc = -2;
  }
  unlink(path);
  return rc;
}

static int cmp_names(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void flush_queue(void) {
  if (!guard_queued()) { set_status(""); return; }
  if (!S.alert_to[0]) { set_status("No alert address: alerts are kept on the phone"); return; }
  if (net_link() != 1) { set_status("Alerts waiting for internet"); return; }
  if (!find_kali()) { set_status("Alerts need Kali's curl (type 'kali setup')"); return; }
  DIR *d = opendir(QDIR);
  if (!d) return;
  char *names[64];
  int n = 0;
  struct dirent *e;
  while ((e = readdir(d)) && n < 64) if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
  closedir(d);
  qsort(names, n, sizeof names[0], cmp_names);
  for (int i = 0; i < n; i++) {
    char p[160], line[200] = "";
    snprintf(p, sizeof p, QDIR "/%s", names[i]);
    FILE *f = fopen(p, "r");
    if (f) { fgets(line, sizeof line, f); fclose(f); }
    char msg[1600];
    build_message(line, msg, sizeof msg);
    int rc = deliver(msg);
    if (rc == 0) {
      unlink(p);
      time_t now = time(0);
      struct tm tm;
      localtime_r(&now, &tm);
      char s[64];
      strftime(s, sizeof s, tr("Last alert delivered at %H:%M"), &tm);
      set_status(s);
    } else {
      set_status(rc == -2 ? "Alert address not understood" : "Delivery failed, retrying");
      break;
    }
  }
  for (int i = 0; i < n; i++) free(names[i]);
}

static void *worker(void *a) {
  (void)a;
  for (;;) {
    pthread_mutex_lock(&gm);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 30;
    /* nothing queued: sleep until an event (no 30 s wake-ups for nothing) */
    while (!kick) {
      pthread_mutex_unlock(&gm);
      int q = guard_queued();
      pthread_mutex_lock(&gm);
      if (kick) break;
      if (!q) pthread_cond_wait(&gc, &gm);
      else if (pthread_cond_timedwait(&gc, &gm, &ts)) break;
    }
    kick = 0;
    pthread_mutex_unlock(&gm);
    flush_queue();
  }
  return 0;
}

void guard_init(void) {
  if (started) return;
  mkdir(GDIR, 0700);
  mkdir(QDIR, 0700);
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  pthread_detach(t);
  started = 1;
}

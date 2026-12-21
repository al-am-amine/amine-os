/* Built-in apps. Each app draws into app_body() below its header. */
#include "apps.h"
#include "i18n.h"
#include "power.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statfs.h>
#include <sys/sysinfo.h>
#include <time.h>

/* ---------------------------------------------------------------- system */

#define HIST 120
static float cpu_hist[HIST];
static int cpu_pos;
static unsigned long long last_total, last_idle;
static uint64_t last_sample;

static float cpu_sample(void) {
  FILE *f = fopen("/proc/stat", "r");
  if (!f) return 0;
  unsigned long long u, n, s, i, w, irq, sirq;
  if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu", &u, &n, &s, &i, &w, &irq, &sirq) != 7) { fclose(f); return 0; }
  fclose(f);
  unsigned long long tot = u + n + s + i + w + irq + sirq, idle = i + w;
  float pct = 0;
  if (last_total && tot > last_total) pct = 100.0f * (1.0f - (float)(idle - last_idle) / (float)(tot - last_total));
  last_total = tot;
  last_idle = idle;
  return pct;
}

static void kv(int *y, const char *k, const char *v) {
  text(&U.fb, F_UI, 19, 20, *y, k, C_MUTED, 255);
  int ascii = 1; /* the mono font has no Arabic: a fallback glyph there sits small and high */
  for (const char *p = v; *p; p++)
    if ((unsigned char)*p >= 0x80) { ascii = 0; break; }
  if (ascii) text(&U.fb, F_MONO, 16, 170, *y, v, C_TEXT, 255);
  else text(&U.fb, F_UI, 18, 170, *y, v, C_TEXT, 255);
  *y += 30;
}

/* processes, heaviest memory first; "End" needs a second tap within 3 s */
#include <dirent.h>
#include <signal.h>
#include <unistd.h>
typedef struct { int pid; long rss_kb; char name[40]; } proc_t;
static proc_t P[24];
static int np, arm_pid;
static uint64_t procs_t, arm_t;

static void scan_procs(void) {
  proc_t all[256];
  int n = 0;
  DIR *d = opendir("/proc");
  struct dirent *e;
  while (d && (e = readdir(d)) && n < 256) {
    int pid = atoi(e->d_name);
    if (pid <= 0) continue;
    char p[64], line[128];
    snprintf(p, sizeof p, "/proc/%d/status", pid);
    FILE *f = fopen(p, "r");
    if (!f) continue;
    proc_t x = {pid, 0, ""};
    while (fgets(line, sizeof line, f)) {
      if (!strncmp(line, "Name:", 5)) sscanf(line + 5, " %39s", x.name);
      else if (!strncmp(line, "VmRSS:", 6)) sscanf(line + 6, "%ld", &x.rss_kb);
    }
    fclose(f);
    if (x.rss_kb > 0) all[n++] = x;
  }
  if (d) closedir(d);
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && all[j].rss_kb > all[j - 1].rss_kb; j--) { proc_t t = all[j]; all[j] = all[j - 1]; all[j - 1] = t; }
  np = n < 24 ? n : 24;
  memcpy(P, all, sizeof(proc_t) * np);
}

static int proc_list(int y) {
  if (U.t - procs_t > 2000 || !procs_t) { scan_procs(); procs_t = U.t; }
  if (arm_pid && U.t - arm_t > 3000) arm_pid = 0;
  text(&U.fb, F_UI, 15, 20, y, "PROCESSES  (by memory)", C_MUTED, 255);
  y += 24;
  for (int i = 0; i < np; i++) {
    char l[64];
    snprintf(l, sizeof l, "%5d  %-18.18s %6ld KB", P[i].pid, P[i].name, P[i].rss_kb);
    text(&U.fb, F_MONO, 15, 20, y + 9, l, P[i].pid == getpid() ? C_ACC : C_TEXT, 255);
    if (P[i].pid != getpid() && P[i].pid != 1) {
      int armed = arm_pid == P[i].pid;
      if (ui_button(ui_id("p-k", P[i].pid), (rect_t){U.fb.w - 86, y + 2, 70, 32}, armed ? "Sure?" : "End", armed ? B_DANGER : B_NORMAL)) {
        if (!armed) { arm_pid = P[i].pid; arm_t = U.t; }
        else { kill(P[i].pid, SIGTERM); arm_pid = 0; procs_t = 0; ui_toast("Signal sent"); }
      }
    }
    y += 36;
  }
  return y;
}

void selftest_section(int *y);

static void sys_draw(void) {
  app_header("System");
  rect_t b = app_body();
  if (U.t - last_sample >= 500) {
    cpu_hist[cpu_pos++ % HIST] = cpu_sample();
    last_sample = U.t;
  }
  static uint64_t tick;
  (void)tick;
  ui_wake(500); /* refresh twice a second, idle otherwise */
  clip(&U.fb, b.x, b.y, b.w, b.h);
  static int content_h = 1200;
  int off = ui_scroll(ui_id("sys", 0), b, content_h);
  int y = b.y + 14 - off, y0 = y;
  /* cpu graph */
  rect_t g = {16, y, U.fb.w - 32, 120};
  rrect(&U.fb, g.x, g.y, g.w, g.h, 12, C_CARD, 255);
  int bw = g.w / HIST + 1;
  for (int i = 0; i < HIST; i++) {
    float v = cpu_hist[(cpu_pos + i) % HIST];
    int h = (int)(v / 100.0f * (g.h - 16));
    if (h > 0) rect_a(&U.fb, g.x + i * g.w / HIST, g.y + g.h - 8 - h, bw, h, v > 80 ? C_WARN : C_ACC, 170);
  }
  char s[96];
  snprintf(s, sizeof s, tr("CPU %.0f%%"), cpu_hist[(cpu_pos - 1 + HIST) % HIST]);
  text(&U.fb, F_UI, 20, g.x + 12, g.y + 8, s, C_TEXT, 255);
  y += 136;

  struct sysinfo si;
  sysinfo(&si);
  int freq = read_int("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", 0) / 1000;
  char gov[32];
  read_str("/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor", gov, sizeof gov);
  snprintf(s, sizeof s, tr("%d MHz  %s"), freq, gov);
  kv(&y, "Processor", s);
  FILE *mf = fopen("/proc/meminfo", "r");
  long total = 0, avail = 0, v;
  char key[64];
  while (mf && fscanf(mf, "%63s %ld kB", key, &v) == 2) {
    if (!strcmp(key, "MemTotal:")) total = v;
    if (!strcmp(key, "MemFree:") || !strcmp(key, "Cached:") || !strcmp(key, "Buffers:")) avail += v;
  }
  if (mf) fclose(mf);
  snprintf(s, sizeof s, tr("%ld / %ld MB free"), avail / 1024, total / 1024);
  kv(&y, "Memory", s);
  /* memory bar */
  rrect(&U.fb, 20, y - 4, U.fb.w - 40, 8, 4, C_CARD2, 255);
  rrect(&U.fb, 20, y - 4, (int)((U.fb.w - 40) * (1.0 - (double)avail / (total ? total : 1))), 8, 4, C_ACC, 255);
  y += 16;
  int cap = read_int("/sys/class/power_supply/battery/capacity", -1);
  int mv = read_int("/sys/class/power_supply/battery/voltage_now", 0) / 1000; /* uV */
  int temp = read_int("/sys/class/power_supply/battery/temp", 0);              /* 0.1 C */
  char st[32];
  read_str("/sys/class/power_supply/battery/status", st, sizeof st);
  snprintf(s, sizeof s, "%d%%  %s", cap, tr(st));
  kv(&y, "Battery", s);
  if (mv) {
    snprintf(s, sizeof s, "%d mV  ·  %.1f °C", mv, temp / 10.0);
    kv(&y, "Cell", s);
  }
  int used, slept;
  uint64_t dms;
  if (pw_discharge(cap, &used, &dms, &slept)) {
    /* how long the charge lasts: what was used since the cable came out, and how much of
       that time the phone spent fully asleep */
    snprintf(s, sizeof s, tr("%d%% in %lluh %02llum  ·  asleep %d%%"), used, (unsigned long long)(dms / 3600000),
             (unsigned long long)(dms / 60000 % 60), slept);
    kv(&y, "Since unplugged", s);
  }
  snprintf(s, sizeof s, tr("%d%% of uptime"), pw_deep_pct());
  kv(&y, "Deep sleep", s);
  snprintf(s, sizeof s, tr("%ldh %02ldm"), si.uptime / 3600, si.uptime / 60 % 60);
  kv(&y, "Uptime", s);
  snprintf(s, sizeof s, "%d", si.procs);
  kv(&y, "Processes", s);
  struct statfs fs;
  if (statfs("/data", &fs) == 0) {
    snprintf(s, sizeof s, tr("%llu MB free"), (unsigned long long)fs.f_bavail * fs.f_bsize >> 20);
    kv(&y, "Storage", s);
  }
  /* no load average: two idle modem kernel threads always add 2 to it on this phone */
  y += 8;
  y = proc_list(y);
  y += 14;
  selftest_section(&y);
  content_h = y - y0 + 20;
  clip_reset(&U.fb);
}

static void sys_enter(void) { cpu_sample(); last_sample = 0; }

/* ----------------------------------------------------------------- notes */

static char note[512];
static int note_loaded;
#define NOTE_PATH "/data/alm/home/note.txt"

static void notes_enter(void) {
  if (note_loaded) return;
  FILE *f = fopen(NOTE_PATH, "r");
  if (f) { size_t n = fread(note, 1, sizeof note - 1, f); note[n] = 0; fclose(f); }
  note_loaded = 1;
}

static void notes_leave(void) {
  FILE *f = fopen(NOTE_PATH, "w");
  if (f) { fputs(note, f); fclose(f); }
  U.focus = 0;
}

static void notes_draw(void) {
  app_header("Quick note");
  rect_t b = app_body();
  ui_field(ui_id("note", 0), (rect_t){16, b.y + 16, U.fb.w - 32, 56}, note, sizeof note, "Type something…", 0);
  ui_wrap(18, b.y + 92, U.fb.w - 36, note[0] ? note : "Text appears here as you type.", 18, note[0] ? C_TEXT : C_MUTED, F_UI);
}

/* ----------------------------------------------------------------- about */

static void about_draw(void) {
  app_header("About");
  rect_t b = app_body();
  int y = b.y + 30;
  text_center(&U.fb, F_LIGHT, 44, y, "AL-AM-AMINE", C_TEXT, 255);
  y += 64;
  text_center(&U.fb, F_UI, 20, y, "personal operating system", C_ACC, 255); /* the mono face spaces Arabic words far apart */
  y += 34;
#ifndef ALM_VERSION
#define ALM_VERSION "dev"
#endif
  text_center(&U.fb, F_MONO, 16, y, ALM_VERSION, C_MUTED, 255);
  y += 44;
  char s[128], k[128];
  read_str("/proc/sys/kernel/osrelease", k, sizeof k);
  snprintf(s, sizeof s, tr("kernel %s"), k);
  text_center(&U.fb, F_MONO, 16, y, s, C_MUTED, 255);
  y += 26;
  text_center(&U.fb, F_MONO, 16, y, "SC6820i · Cortex-A5 1GHz · Mali-400", C_MUTED, 255);
  y += 26;
  text_center(&U.fb, F_MONO, 16, y, "480x800 · BCM4330 Wi-Fi/BT", C_MUTED, 255);
}

/* Keyboard lives in kbd_app.c (APP_KBD) */
/* Terminal lives in term.c (APP_TERM) */
/* Network lives in net_app.c (APP_NET) */
static const app_t A_SYS = {"System", "cpu · memory · power", 0, sys_draw, sys_enter, 0};
/* Files lives in files_app.c (APP_FILES) */
static const app_t A_NOTE = {"Note", "quick text", 0, notes_draw, notes_enter, notes_leave};
static const app_t A_ABOUT = {"About", "AL-AM-AMINE", 0, about_draw, 0, 0};

static app_t list_store[16];
static const app_t *list[16];
static int nlist;

void apps_init(void) {
  const app_t *src[] = {&APP_VAULT, &APP_KBD, &APP_SYMS, &APP_TERM, &APP_KALI, &APP_NET, &APP_AUDIO, &A_SYS, &APP_FILES, &A_NOTE, &APP_SETTINGS, &A_ABOUT};
  /* one solid colour per app, muted so the names, not the icons, carry the screen;
   * vault, keyboard, symbols, terminal, kali, network, audio, system, files, note, settings, about */
  uint32_t t1[] = {rgb(46, 122, 222), rgb(86, 96, 122), rgb(98, 100, 206), rgb(46, 54, 70), rgb(32, 78, 160), rgb(22, 140, 160),
                   rgb(122, 92, 200), rgb(66, 96, 140), rgb(40, 134, 210), rgb(150, 120, 60), rgb(92, 100, 118), rgb(70, 110, 170)};
  uint32_t *t2 = t1;
  nlist = sizeof src / sizeof src[0];
  for (int i = 0; i < nlist; i++) {
    list_store[i] = *src[i];
    list_store[i].tint = t1[i];
    list_store[i].tint2 = t2[i];
    list[i] = &list_store[i];
  }
}

const app_t **app_list(int *n) {
  *n = nlist;
  return list;
}

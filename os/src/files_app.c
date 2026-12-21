/* Files: browse the SD card and home, view text, make folders, delete (two taps). */
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"

#define MAXE 400
typedef struct { char name[96]; int dir; long long size; time_t mt; } ent_t;
static ent_t E[MAXE];
static int ne, loaded;
static char cwd[512] = "/sdcard";
static char view_path[600];
static char *view_buf;
static int arm_del = -1;
static uint64_t arm_t;
static char newname[64];
static int naming;

static int cmp(const void *a, const void *b) {
  const ent_t *x = a, *y = b;
  if (x->dir != y->dir) return y->dir - x->dir;
  return strcasecmp(x->name, y->name);
}

static void load(void) {
  ne = 0;
  DIR *d = opendir(cwd);
  if (d) {
    struct dirent *e;
    while ((e = readdir(d)) && ne < MAXE) {
      if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
      char p[620];
      snprintf(p, sizeof p, "%s/%s", cwd, e->d_name);
      struct stat st;
      if (lstat(p, &st)) continue;
      ent_t *x = &E[ne++];
      snprintf(x->name, sizeof x->name, "%s", e->d_name);
      x->dir = S_ISDIR(st.st_mode);
      x->size = st.st_size;
      x->mt = st.st_mtime;
    }
    closedir(d);
  }
  qsort(E, ne, sizeof E[0], cmp);
  loaded = 1;
  arm_del = -1;
}

static void human(long long n, char *o, int cap) {
  const char *u[] = {"B", "KB", "MB", "GB"};
  double v = n;
  int i = 0;
  while (v >= 1024 && i < 3) { v /= 1024; i++; }
  snprintf(o, cap, i ? "%.1f %s" : "%.0f %s", v, u[i]);
}

static void up(void) {
  char *s = strrchr(cwd, '/');
  if (s && s != cwd) *s = 0;
  else strcpy(cwd, "/");
  loaded = 0;
}

static void close_view(void) {
  free(view_buf);
  view_buf = 0;
  view_path[0] = 0;
}

static int rm_rf(const char *p) {
  struct stat st;
  if (lstat(p, &st)) return -1;
  if (S_ISDIR(st.st_mode)) {
    DIR *d = opendir(p);
    if (d) {
      struct dirent *e;
      while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char c[700];
        snprintf(c, sizeof c, "%s/%s", p, e->d_name);
        rm_rf(c);
      }
      closedir(d);
    }
    return rmdir(p);
  }
  return unlink(p);
}

static void f_enter(void) {
  struct stat st;
  if (stat(cwd, &st)) strcpy(cwd, "/data/alm/home");
  loaded = 0;
}
static void f_leave(void) { close_view(); naming = 0; U.focus = 0; }
static int f_back(void) {
  if (view_buf) { close_view(); return 1; }
  if (naming) { naming = 0; U.focus = 0; return 1; }
  if (strcmp(cwd, "/sdcard") && strcmp(cwd, "/data/alm/home") && strcmp(cwd, "/")) { up(); return 1; }
  return 0;
}

static void f_draw(void) {
  if (!loaded) load();
  app_header(view_buf ? "Viewer" : "Files");
  rect_t body = app_body();
  int W = U.fb.w;

  if (view_buf) {
    text(&U.fb, F_MONO, 15, 16, body.y + 6, view_path, C_ACC, 255);
    rect_t v = {0, body.y + 28, W, body.h - 28};
    clip(&U.fb, v.x, v.y, v.w, v.h);
    static int vh = 1000;
    int off = ui_scroll(ui_id("f-view", 0), v, vh);
    int y = v.y + 6 - off, y0 = y;
    char *save, *line = strtok_r(view_buf, "\n", &save);
    /* strtok_r mutates: restore newlines afterwards so redraws work */
    while (line) {
      if (y > v.y - 20 && y < v.y + v.h) text(&U.fb, F_MONO, 14, 10, y, line, C_TEXT, 255);
      y += 16;
      char *next = strtok_r(0, "\n", &save);
      if (next) next[-1] = '\n';
      line = next;
    }
    vh = y - y0 + 20;
    clip_reset(&U.fb);
    return;
  }

  /* location chips */
  int cw3 = (W - 28 - 16) / 3;
  if (ui_button(ui_id("f-sd", 0), (rect_t){14, body.y + 6, cw3, 38}, "SD card", !strncmp(cwd, "/sdcard", 7) ? B_ACCENT : B_NORMAL)) { strcpy(cwd, "/sdcard"); loaded = 0; }
  if (ui_button(ui_id("f-home", 0), (rect_t){14 + cw3 + 8, body.y + 6, cw3, 38}, "Home", !strncmp(cwd, "/data/alm/home", 14) ? B_ACCENT : B_NORMAL)) { strcpy(cwd, "/data/alm/home"); loaded = 0; }
  if (ui_button(ui_id("f-root", 0), (rect_t){14 + 2 * (cw3 + 8), body.y + 6, cw3, 38}, "System", !strncmp(cwd, "/sdcard", 7) || !strncmp(cwd, "/data/alm/home", 14) ? B_NORMAL : B_ACCENT)) { strcpy(cwd, "/"); loaded = 0; }
  int y = body.y + 54;
  struct statfs sf;
  char info[96] = "";
  int nomedia = 0;
  if (!statfs(cwd, &sf) && sf.f_blocks == 0) {
    nomedia = 1; /* the bare /sdcard mount point: nothing is mounted there (said once, below) */
  } else if (!statfs(cwd, &sf)) {
    char fr[16], tot[16];
    human((long long)sf.f_bavail * sf.f_bsize, fr, sizeof fr);
    human((long long)sf.f_blocks * sf.f_bsize, tot, sizeof tot);
    snprintf(info, sizeof info, tr("%s free of %s"), fr, tot);
  }
  text(&U.fb, F_MONO, 15, 16, y, cwd, C_BLUE, 255);
  text(&U.fb, F_UI, 15, W - 16 - text_width(F_UI, 15, info), y, info, C_MUTED, 255);
  y += 22;
  if (!nomedia) { /* nothing to go up from or make a folder in without a card */
    if (strcmp(cwd, "/") && ui_button(ui_id("f-up", 0), (rect_t){14, y, 96, 36}, "Up", B_NORMAL)) up();
    if (ui_button(ui_id("f-mk", 0), (rect_t){118, y, 136, 36}, "New folder", B_NORMAL)) { naming = 1; newname[0] = 0; U.focus = ui_id("f-name", 0); }
    y += 46;
  }
  if (naming) {
    ui_field(ui_id("f-name", 0), (rect_t){14, y, W - 28 - 86, 44}, newname, sizeof newname, "Folder name", 0);
    if ((ui_button(ui_id("f-ok", 0), (rect_t){W - 14 - 78, y, 78, 44}, "Make", B_ACCENT) || U.kb_enter) && newname[0] && !strchr(newname, '/')) {
      char p[620];
      snprintf(p, sizeof p, "%s/%s", cwd, newname);
      ui_toast(mkdir(p, 0700) ? strerror(errno) : "Folder created");
      naming = 0;
      U.focus = 0;
      loaded = 0;
    }
    y += 52;
  }

  rect_t list = {0, y, W, U.fb.h - y - ui_kb_height()};
  clip(&U.fb, list.x, list.y, list.w, list.h);
  int off = ui_scroll(ui_id("f-list", 0), list, ne * 58 + 20);
  if (!ne) text_center(&U.fb, F_UI, 18, y + 30, nomedia ? "No SD card inserted" : access(cwd, R_OK) ? "Not available" : "Empty folder", C_MUTED, 255);
  if (arm_del >= 0 && U.t - arm_t > 3000) arm_del = -1;
  for (int i = 0; i < ne; i++) {
    int ry = y + i * 58 - off;
    if (ry < y - 60 || ry > list.y + list.h) continue;
    rect_t r = {10, ry, W - 20 - 60, 54};
    if (ui_button(ui_id("f-e", i), r, "", B_LIST)) {
      char p[620];
      snprintf(p, sizeof p, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", E[i].name);
      if (E[i].dir) { snprintf(cwd, sizeof cwd, "%s", p); loaded = 0; return; }
      FILE *f = fopen(p, "rb");
      if (f) {
        view_buf = calloc(1, 64 * 1024 + 1);
        int n = fread(view_buf, 1, 64 * 1024, f);
        fclose(f);
        for (int k = 0; k < n; k++) if ((unsigned char)view_buf[k] < 9 || ((unsigned char)view_buf[k] > 13 && (unsigned char)view_buf[k] < 32)) view_buf[k] = '.';
        snprintf(view_path, sizeof view_path, "%s", p);
      } else ui_toast(strerror(errno));
      return;
    }
    uint32_t ic = E[i].dir ? C_ACC : C_PURP;
    rrect(&U.fb, 22, ry + 11, 32, 32, 8, mix(ic, C_BG, 90), 255);
    text(&U.fb, F_UI, 17, 33, ry + 17, E[i].dir ? "D" : "F", C_TEXT, 255);
    text(&U.fb, F_UI, 19, 66, ry + 8, E[i].name, C_TEXT, 255);
    char d[64], sz[16];
    struct tm tm;
    localtime_r(&E[i].mt, &tm);
    char ds[24];
    strftime(ds, sizeof ds, "%d %b %Y %H:%M", &tm);
    human(E[i].size, sz, sizeof sz);
    snprintf(d, sizeof d, "%s  %s", E[i].dir ? "folder" : sz, ds);
    text(&U.fb, F_UI, 15, 66, ry + 32, d, C_MUTED, 255);
    int armed = arm_del == i;
    if (ui_button(ui_id("f-del", i), (rect_t){W - 70, ry + 7, 60, 40}, armed ? "Sure?" : "Del", armed ? B_DANGER : B_GHOST)) {
      if (!armed) { arm_del = i; arm_t = U.t; }
      else {
        char p[620];
        snprintf(p, sizeof p, "%s/%s", cwd, E[i].name);
        ui_toast(rm_rf(p) ? "Could not delete" : "Deleted");
        loaded = 0;
      }
    }
  }
  if (arm_del >= 0) ui_wake(500);
  clip_reset(&U.fb);
}

const app_t APP_FILES = {"Files", "SD card · home", 0, f_draw, f_enter, f_leave, f_back, 0};

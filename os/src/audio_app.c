/* Audio: the control panel of alm-audio (Bluetooth / Wi-Fi receiver -> jack).
 * The daemon owns the sound; this page only mirrors it. All socket traffic
 * happens on one worker thread, never inside a frame. */
#include <dirent.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"
#include "settings.h"
#include "icons.h"

#define SOCK "/tmp/alm/audio.sock"
#define DAEMON "/data/alm/bin/alm-audio"
#define NB 10

/* ------------------------------------------------------------ daemon link */

static int cmd(const char *c, char *r, int cap) {
  int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (s < 0) return -1;
  struct sockaddr_un a;
  memset(&a, 0, sizeof a);
  a.sun_family = AF_UNIX;
  strcpy(a.sun_path, SOCK);
  struct timeval tv = {0, 400000};
  setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  int n = -1;
  if (connect(s, (struct sockaddr *)&a, sizeof a) == 0 && write(s, c, strlen(c)) == (ssize_t)strlen(c)) {
    n = 0;
    while (n < cap - 1) {
      ssize_t k = read(s, r + n, cap - 1 - n);
      if (k <= 0) break;
      n += (int)k;
    }
    r[n] = 0;
  }
  close(s);
  return n;
}

/* start the engine if it is not running (called at boot and from this page) */
#define RUNNER "/data/alm/bin/alm-run"

/* is a supervisor already looking after the engine (it may be between restarts)? */
static int supervised(void) {
  DIR *d = opendir("/proc");
  if (!d) return 0;
  struct dirent *e;
  int found = 0;
  while (!found && (e = readdir(d))) {
    if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
    char p[40], c[256];
    snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
    int f = open(p, O_RDONLY | O_CLOEXEC);
    if (f < 0) continue;
    ssize_t n = read(f, c, sizeof c - 1);
    close(f);
    if (n <= 0) continue;
    c[n] = 0;
    const char *b = strrchr(c, '/'); /* argv[0] alone (NUL-terminated) */
    if (strcmp(b ? b + 1 : c, "alm-run")) continue;
    for (ssize_t i = 0; i + 9 <= n; i++)
      if (!memcmp(c + i, "alm-audio", 9)) { found = 1; break; }
  }
  closedir(d);
  return found;
}

void audio_autostart(void) {
  char r[16];
  if (cmd("ping\n", r, sizeof r) >= 0 || access(DAEMON, X_OK) || supervised()) return;
  pid_t p = fork();
  if (p == 0) {
    if (fork()) _exit(0); /* the grandchild is adopted by init: no zombie, no wait */
    setsid();
    for (int fd = 0; fd < 256; fd++) close(fd);
    open("/dev/null", O_RDONLY);
    open("/tmp/alm/audio.log", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    dup2(1, 2);
    fcntl(1, F_SETFD, 0);
    signal(SIGCHLD, SIG_DFL);
    /* under the supervisor: the engine comes back by itself if it ever dies */
    if (!access(RUNNER, X_OK)) execl(RUNNER, RUNNER, "-r", "--", DAEMON, (char *)0);
    execl(DAEMON, DAEMON, (char *)0);
    _exit(1);
  }
  if (p > 0) waitpid(p, 0, 0);
}

/* what the user controls (mirror; the page is authoritative once loaded) */
typedef struct {
  int vol, pre, bass, treble, bal; /* tenths of dB; balance -100..100 */
  int xfeed, mono, mute, level, out, bt, net, buffer;
  int eq[NB]; /* tenths of dB */
} ctl_t;

/* what the engine reports */
typedef struct {
  int alive, playing, rate, buf, jack, xruns;
  float pk[2];
  char src[16], peer[40], codec[48], from[24], fmt[48];
} stat_t;

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int started, active, loaded;
static ctl_t C, sent;       /* page state, last state the engine acknowledged */
static stat_t St;
static uint64_t changed_at; /* last edit: save once the user stops */
static int need_save;

static const char *kv(const char *s, const char *k, char *o, int cap) {
  char pat[24];
  snprintf(pat, sizeof pat, " %s=", k);
  const char *p = strstr(s, pat);
  if (!p && !strncmp(s, pat + 1, strlen(pat + 1))) p = s - 1;
  o[0] = 0;
  if (!p) return o;
  p += strlen(pat);
  int i = 0;
  while (*p && *p != ' ' && *p != '\n' && i < cap - 1) o[i++] = *p++;
  o[i] = 0;
  return o;
}
static float kf(const char *s, const char *k) { char v[32]; return (float)atof(kv(s, k, v, sizeof v)); }

/* ---- master volume, driven by the hardware keys from anywhere in the UI ----
 * The daemon owns the sound; these talk to it directly (its own socket per call)
 * and keep the Audio page's mirror (C/sent) in step so the two never fight. */
#define VOL_MIN (-600) /* tenths of dB: -60 dB reads as 0% */
#define VOL_STEP 20    /* 2 dB per key press */
static int gv_have, gv_vol, gv_mute, gv_alive;

static void vol_seed(void) {
  char r[1024];
  if (cmd("get\n", r, sizeof r) > 0 && !strncmp(r, "playing=", 8)) {
    gv_vol = (int)lrintf(kf(r, "vol") * 10);
    gv_mute = (int)kf(r, "mute");
    gv_alive = 1;
  } else gv_alive = 0;
  gv_have = 1;
}

static void vol_send(const char *line) {
  char r[16];
  cmd(line, r, sizeof r);
  cmd("save\n", r, sizeof r);
}

int audio_vol_pct(void) {
  if (!gv_have) vol_seed();
  int v = gv_vol < VOL_MIN ? VOL_MIN : gv_vol > 0 ? 0 : gv_vol;
  return (v - VOL_MIN) * 100 / (0 - VOL_MIN);
}
int audio_vol_muted(void) { if (!gv_have) vol_seed(); return gv_mute; }
int audio_vol_alive(void) { if (!gv_have) vol_seed(); return gv_alive; }

/* returns 1 if it moved, 0 if already at the end (for a boundary buzz) */
int audio_vol_step(int up) {
  if (!gv_have) vol_seed();
  int nv = gv_vol + (up ? VOL_STEP : -VOL_STEP);
  if (nv > 0) nv = 0;
  if (nv < VOL_MIN) nv = VOL_MIN;
  int moved = nv != gv_vol;
  int wasmute = gv_mute;
  gv_vol = nv;
  if (gv_mute && up) gv_mute = 0; /* nudging up un-mutes */
  char line[48], r[16];
  snprintf(line, sizeof line, "set vol %.1f\n", gv_vol / 10.0);
  cmd(line, r, sizeof r);                       /* apply now; persist later, on audio_vol_save */
  if (wasmute && !gv_mute) cmd("set mute 0\n", r, sizeof r);
  pthread_mutex_lock(&m);
  C.vol = sent.vol = gv_vol;
  C.mute = sent.mute = gv_mute;
  pthread_mutex_unlock(&m);
  return moved;
}

void audio_vol_save(void) { char r[16]; cmd("save\n", r, sizeof r); }

int audio_vol_mute_toggle(void) {
  if (!gv_have) vol_seed();
  gv_mute = !gv_mute;
  vol_send(gv_mute ? "set mute 1\n" : "set mute 0\n");
  pthread_mutex_lock(&m);
  C.mute = sent.mute = gv_mute;
  pthread_mutex_unlock(&m);
  return gv_mute;
}


static void parse(const char *r, int with_ctl) {
  char v[64];
  stat_t s = {.alive = 1};
  s.playing = (int)kf(r, "playing");
  s.rate = (int)kf(r, "rate");
  s.buf = (int)kf(r, "buf_ms");
  s.jack = (int)kf(r, "jack");
  s.xruns = (int)kf(r, "xruns");
  s.pk[0] = kf(r, "peakL");
  s.pk[1] = kf(r, "peakR");
  snprintf(s.src, sizeof s.src, "%s", kv(r, "src", v, sizeof v));
  snprintf(s.peer, sizeof s.peer, "%s", kv(r, "bt_peer", v, sizeof v));
  snprintf(s.from, sizeof s.from, "%s", kv(r, "net_from", v, sizeof v));
  /* the free-text fields contain spaces: take them up to the next key */
  const char *f = strstr(r, " net_fmt=");
  if (f) { f += 9; const char *e = strstr(f, " vol="); snprintf(s.fmt, sizeof s.fmt, "%.*s", e ? (int)(e - f) : 0, f); }
  f = strstr(r, " bt_codec=");
  if (f) { f += 10; const char *e = strstr(f, " net="); snprintf(s.codec, sizeof s.codec, "%.*s", e ? (int)(e - f) : 0, f); }
  pthread_mutex_lock(&m);
  St = s;
  if (with_ctl) {
    ctl_t c;
    c.vol = (int)lrintf(kf(r, "vol") * 10);
    c.pre = (int)lrintf(kf(r, "pre") * 10);
    c.bass = (int)lrintf(kf(r, "bass") * 10);
    c.treble = (int)lrintf(kf(r, "treble") * 10);
    c.bal = (int)lrintf(kf(r, "bal") * 100);
    c.xfeed = (int)kf(r, "xfeed");
    c.mono = (int)kf(r, "mono");
    c.mute = (int)kf(r, "mute");
    c.level = (int)kf(r, "level");
    c.out = (int)kf(r, "out");
    c.bt = (int)kf(r, "bt");
    c.net = (int)kf(r, "net");
    c.buffer = (int)kf(r, "buffer");
    for (int i = 0; i < NB; i++) { char k[8]; snprintf(k, sizeof k, "eq%d", i); c.eq[i] = (int)lrintf(kf(r, k) * 10); }
    C = sent = c;
    loaded = 1;
    gv_vol = c.vol; gv_mute = c.mute; gv_alive = 1; gv_have = 1;
  }
  pthread_mutex_unlock(&m);
}

/* the engine took the line: it answered OK (busy, restarting or a timeout is not OK) */
static int sent_ok(const char *line) {
  char r[64];
  return cmd(line, r, sizeof r) > 0 && !strncmp(r, "OK", 2);
}

/* Send every field that differs from what the engine has. A field counts as sent
 * only when the engine said OK; the others go again on the next round. Marking
 * everything sent regardless left the page showing an output or a source that
 * the engine never switched to. */
static int push(void) {
  pthread_mutex_lock(&m);
  ctl_t c = C, o = sent;
  pthread_mutex_unlock(&m);
  char line[64];
  int any = 0;
#define DB(f, k) if (c.f != o.f) { snprintf(line, sizeof line, "set " k " %.1f\n", c.f / 10.0); if (sent_ok(line)) { o.f = c.f; any = 1; } }
#define IN(f, k) if (c.f != o.f) { snprintf(line, sizeof line, "set " k " %d\n", c.f); if (sent_ok(line)) { o.f = c.f; any = 1; } }
  DB(vol, "vol") DB(pre, "pre") DB(bass, "bass") DB(treble, "treble")
  if (c.bal != o.bal) { snprintf(line, sizeof line, "set bal %.2f\n", c.bal / 100.0); if (sent_ok(line)) { o.bal = c.bal; any = 1; } }
  IN(xfeed, "xfeed") IN(mono, "mono") IN(mute, "mute") IN(level, "level") IN(out, "out") IN(bt, "bt") IN(net, "net")
  IN(buffer, "buffer")
  for (int i = 0; i < NB; i++)
    if (c.eq[i] != o.eq[i]) { snprintf(line, sizeof line, "set eq%d %.1f\n", i, c.eq[i] / 10.0); if (sent_ok(line)) { o.eq[i] = c.eq[i]; any = 1; } }
#undef DB
#undef IN
  pthread_mutex_lock(&m);
  sent = o;
  pthread_mutex_unlock(&m);
  return any;
}

static void *worker(void *a) {
  (void)a;
  uint64_t last_start = 0;
  for (;;) {
    pthread_mutex_lock(&m);
    while (!active && !need_save) pthread_cond_wait(&cv, &m);
    int ld = loaded, act = active;
    pthread_mutex_unlock(&m);
    if (ld) push();
    if (!act) { /* the page closed with edits pending: store them and sleep */
      char r[16];
      pthread_mutex_lock(&m);
      need_save = 0;
      pthread_mutex_unlock(&m);
      if (ld) cmd("save\n", r, sizeof r);
      continue;
    }
    char r[1024];
    if (cmd("get\n", r, sizeof r) > 0 && !strncmp(r, "playing=", 8)) {
      parse(r, !ld);
      pthread_mutex_lock(&m);
      int sv = need_save && now_ms() - changed_at > 1500;
      if (sv) need_save = 0;
      pthread_mutex_unlock(&m);
      if (sv) cmd("save\n", r, sizeof r);
    } else {
      pthread_mutex_lock(&m);
      St.alive = 0;
      loaded = 0;
      pthread_mutex_unlock(&m);
      if (now_ms() - last_start > 5000) { last_start = now_ms(); audio_autostart(); }
    }
    ui_wake(0);
    pthread_mutex_lock(&m);
    int fast = St.playing;
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    long add = (fast ? 90 : 400) * 1000000L;
    ts.tv_nsec += add;
    while (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
    pthread_cond_timedwait(&cv, &m, &ts);
    pthread_mutex_unlock(&m);
  }
  return 0;
}

static void touch(void) {
  changed_at = now_ms();
  need_save = 1;
  pthread_cond_signal(&cv); /* send it now, not on the next tick */
}

/* ------------------------------------------------------------ widgets */

#define MX 14
#define CW (U.fb.w - 2 * MX)

static void title(int *y, const char *t) {
  *y += 18;
  ui_section_title(MX + 6, *y, t);
  *y += 26;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

/* horizontal slider; bipolar ones fill from the centre. step snaps the value. */
static int hslider(unsigned id, rect_t r, int *v, int lo, int hi, int step, int bipolar) {
  int changed = 0;
  rect_t hit = {r.x - 14, r.y - 12, r.w + 28, r.h + 24};
  if (ui_drag(id, hit, 0, 0)) {
    int x = clampi(U.px - U.fb.ox - r.x, 0, r.w);
    int nv = lo + (int)((long long)(hi - lo) * x / r.w);
    nv = (nv - lo + step / 2) / step * step + lo;
    if (bipolar && abs(nv) < step * 2) nv = 0; /* a soft detent at zero */
    nv = clampi(nv, lo, hi);
    if (nv != *v) { *v = nv; changed = 1; }
  }
  int ty = r.y + r.h / 2 - 3;
  int px = r.x + (int)((long long)(*v - lo) * r.w / (hi - lo));
  rrect(&U.fb, r.x, ty, r.w, 6, 3, C_CARD2, 255);
  if (bipolar) {
    int cx = r.x + (int)((long long)(0 - lo) * r.w / (hi - lo));
    int a = px < cx ? px : cx, b = px < cx ? cx : px;
    rect(&U.fb, cx - 1, ty - 5, 2, 16, C_LINE);
    if (b - a > 0) rect(&U.fb, a, ty, b - a, 6, C_ACC);
  } else if (px - r.x > 1) rrect(&U.fb, r.x, ty, px - r.x > 6 ? px - r.x : 6, 6, 3, C_ACC, 255);
  float hv = ui_anim(id, U.active == id ? 1 : 0, 20);
  circle(&U.fb, px, ty + 4, 14 + (int)(hv * 3), rgb(0, 0, 0), 70);
  circle(&U.fb, px, ty + 3, 13 + (int)(hv * 3), C_TEXT, 255);
  return changed;
}

/* row: title at the left, value at the right, slider under it */
static int slider_row(const char *key, int *y, const char *name, const char *val, int *v, int lo, int hi, int step, int bip) {
  text(&U.fb, F_UI, 21, MX + 18, *y + 16, name, C_TEXT, 255);
  int w = text_width(F_UI, 20, val);
  text(&U.fb, F_UI, 20, MX + CW - 18 - w, *y + 17, val, C_MUTED, 255);
  int c = hslider(ui_id(key, 0), (rect_t){MX + 26, *y + 52, CW - 52, 28}, v, lo, hi, step, bip);
  *y += 96;
  return c;
}

static int toggle_row(const char *key, int y, int icon, uint32_t tint, const char *t, int *v, int div) {
  ui_row(ui_id(key, 0), (rect_t){MX, y, CW, ROW_H}, icon, tint, t, 0, 0, div);
  return ui_toggle(ui_id(key, 1), MX + CW - 58 - 16, y + (ROW_H - 34) / 2, v);
}

static void fmt_db(char *o, int cap, int tenths, int plus) {
  if (tenths == 0) snprintf(o, cap, "0 dB");
  else snprintf(o, cap, plus && tenths > 0 ? "+%.1f dB" : "%.1f dB", tenths / 10.0);
}

/* level meter: -48..0 dBFS, green -> amber -> red, with a slow peak-hold tick */
static void meter(int x, int y, int w, int h, float lin, float *hold, const char *ch) {
  float db = lin > 1e-6f ? 20 * log10f(lin) : -120;
  float t = (db + 48) / 48;
  t = t < 0 ? 0 : t > 1 ? 1 : t;
  if (t > *hold) *hold = t;
  else *hold -= (float)U.dt / 1500.f;
  if (*hold < 0) *hold = 0;
  text(&U.fb, F_UI, 17, x, y - 3, ch, C_MUTED, 255);
  x += 22;
  w -= 22;
  rrect(&U.fb, x, y, w, h, h / 2, C_CARD2, 255);
  int fw = (int)(t * w);
  if (fw > 2) rrect(&U.fb, x, y, fw, h, h / 2, t > 0.9f ? C_BAD : C_ACC, 255); /* red only near clipping */
  int hx = x + (int)(*hold * w);
  if (*hold > 0.01f) rect(&U.fb, hx - 2, y - 2, 3, h + 4, *hold > 0.97f ? C_BAD : C_TEXT);
}

/* ------------------------------------------------------------ presets */

static const char *pre_names[] = {"Flat", "Bass", "Vocal", "Bright", "Warm", "Loud"};
static const signed char pre_db[][NB] = {
    {0, 0, 0, 0, 0, 0, 0, 0, 0, 0},       {6, 5, 4, 2, 0, 0, 0, 0, 0, 0},     {-2, -2, -1, 0, 2, 3, 3, 2, 0, -1},
    {0, 0, 0, 0, 0, 0, 1, 3, 4, 5},       {3, 3, 2, 1, 0, 0, -1, -2, -2, -3}, {5, 4, 2, 0, -1, 0, 1, 2, 4, 4}};
static const char *band_lbl[NB] = {"31", "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};

/* ten vertical faders, -12..+12 dB in 0.5 dB steps */
static int eq_faders(int y, int h, int *eq) {
  int changed = 0, colw = CW / NB, top = y + 30, bot = y + h - 40, span = bot - top;
  int zero = top + span / 2;
  rect_a(&U.fb, MX + 10, zero, CW - 20, 1, C_LINE, 255);
  for (int i = 0; i < NB; i++) {
    int cx = MX + colw * i + colw / 2;
    unsigned id = ui_id("eqf", i);
    rect_t hit = {cx - colw / 2, top - 16, colw, span + 32};
    int ky0 = zero - eq[i] * (span / 2) / 120;
    int on_knob = U.pressed && abs(U.py - U.fb.oy - ky0) < 30 && abs(U.px - U.fb.ox - cx) < colw / 2;
    if (ui_drag(id, hit, 1, on_knob)) { /* grab the knob and slide; a tap on the track jumps */
      int py = clampi(U.py - U.fb.oy - top, 0, span);
      int nv = 120 - 240 * py / span;
      nv = (nv + (nv >= 0 ? 2 : -2)) / 5 * 5;
      if (abs(nv) < 8) nv = 0;
      nv = clampi(nv, -120, 120);
      if (nv != eq[i]) { eq[i] = nv; changed = 1; }
    }
    int ky = zero - eq[i] * (span / 2) / 120;
    rrect(&U.fb, cx - 3, top, 6, span, 3, C_CARD2, 255);
    int a = ky < zero ? ky : zero, b = ky < zero ? zero : ky;
    if (b - a > 0) rrect(&U.fb, cx - 3, a, 6, b - a, 3, C_ACC, 255);
    float hv = ui_anim(id, U.active == id ? 1 : 0, 20);
    circle(&U.fb, cx, ky + 1, 12 + (int)(hv * 3), rgb(0, 0, 0), 70);
    circle(&U.fb, cx, ky, 11 + (int)(hv * 3), C_TEXT, 255);
    int lw = text_width(F_UI, 15, band_lbl[i]);
    text(&U.fb, F_UI, 15, cx - lw / 2, bot + 18, band_lbl[i], C_MUTED, 255);
    if (eq[i] || U.active == id) {
      char v[12];
      snprintf(v, sizeof v, eq[i] > 0 ? "+%g" : "%g", eq[i] / 10.0);
      int vw = text_width(F_UI, 15, v);
      text(&U.fb, F_UI, 15, cx - vw / 2, y + 4, v, U.active == id ? C_ACC : C_TEXT, 255);
    }
  }
  return changed;
}

/* ------------------------------------------------------------ page */

static void au_draw(void) {
  pthread_mutex_lock(&m);
  stat_t s = St;
  int ld = loaded;
  ctl_t c = C;
  pthread_mutex_unlock(&m);
  ctl_t c0 = c;

  app_header("Audio");
  rect_t view = app_body();
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 2000;
  int off = ui_scroll(ui_id("aud", 0), view, content_h);
  int y = view.y - off, y0 = y;
  char v[96], v2[96];

  /* ------------------------------------------------------- now playing */
  y += 12;
  ui_card((rect_t){MX, y, CW, 196});
  {
    const char *head = !s.alive ? "Starting the audio engine" : !s.playing ? "Nothing playing"
                       : !strcmp(s.src, "wifi") ? "Wi-Fi · lossless" : "Bluetooth";
    uint32_t tint = !s.alive ? C_WARN : s.playing ? C_ACC : C_MUTED;
    circle(&U.fb, MX + 40, y + 42, 22, s.playing ? C_ACC2 : C_CARD2, 255);
    icon_draw(&U.fb, IC_MUSIC, MX + 40, y + 42, 26, tint, 255);
    text(&U.fb, F_UI, 24, MX + 76, y + 22, head, C_TEXT, 255);
    if (s.playing && !strcmp(s.src, "wifi")) snprintf(v, sizeof v, "%s · %s", s.fmt, s.from);
    else if (s.playing) snprintf(v, sizeof v, "%s · %s", s.codec, s.peer);
    else if (s.alive && !S.bt) snprintf(v, sizeof v, "Bluetooth is off: Wi-Fi streaming only");
    else if (s.alive && !S.bt_visible) snprintf(v, sizeof v, "Paired devices only · Keyboard > Pair new");
    else if (s.alive) snprintf(v, sizeof v, "Pair from your phone or stream from your PC");
    else snprintf(v, sizeof v, "Waiting for alm-audio");
    text(&U.fb, F_UI, 17, MX + 76, y + 54, v, C_MUTED, 255);
    static float hold[2];
    meter(MX + 20, y + 96, CW - 40, 14, s.playing ? s.pk[0] : 0, &hold[0], "L");
    meter(MX + 20, y + 124, CW - 40, 14, s.playing ? s.pk[1] : 0, &hold[1], "R");
    const char *dest = c.out == 2 ? "Phone speaker" : c.out == 1 ? (s.jack ? "Cable jack" : "Cable jack (not plugged)")
                                  : s.jack ? "Cable jack" : "Phone speaker";
    snprintf(v, sizeof v, tr("Out: %s"), tr(dest));
    text(&U.fb, F_UI, 17, MX + 20, y + 152, v, s.jack || c.out == 2 ? C_TEXT : C_MUTED, 255);
    if (s.playing) {
      snprintf(v2, sizeof v2, tr("buffer %d ms%s"), s.buf, s.xruns ? tr(" · dropouts") : "");
      int w = text_width(F_UI, 17, v2);
      text(&U.fb, F_UI, 17, MX + CW - 20 - w, y + 152, v2, s.xruns ? C_WARN : C_MUTED, 255);
    }
  }
  y += 196;

  if (!ld) {
    y += 20;
    text_center(&U.fb, F_UI, 20, y + 10, s.alive ? "Loading" : "The engine starts by itself", C_MUTED, 255);
    content_h = y + 80 - y0;
    return;
  }

  /* ------------------------------------------------------------ volume */
  title(&y, "Volume");
  ui_card((rect_t){MX, y, CW, 96 + ROW_H});
  fmt_db(v, sizeof v, c.vol, 0);
  slider_row("vol", &y, "Volume", c.mute ? "muted" : v, &c.vol, -600, 0, 5, 0);
  rect(&U.fb, MX + 18, y - 1, CW - 18, 1, C_LINE);
  toggle_row("mute", y, IC_MUSIC, C_BAD, "Mute", &c.mute, 0);
  y += ROW_H;

  /* ------------------------------------------------------------ output */
  title(&y, "Output");
  {
    static const char *ol[] = {"Auto", "Jack only", "Speaker"};
    int ni = ui_segmented(ui_id("out", 0), (rect_t){MX, y, CW, 48}, ol, 3, c.out);
    if (ni >= 0) c.out = ni;
    y += 58;
  }
  ui_card((rect_t){MX, y, CW, 96});
  snprintf(v, sizeof v, "%d%%", c.level);
  slider_row("lvl", &y, "Amplifier level", v, &c.level, 0, 100, 1, 0);
  y += 8;
  y += ui_wrap(MX + 6, y, CW - 12, "Keep the amplifier near 80% and set loudness with Volume: the digital path stays clean and the "
                                    "analog stage never clips.", 17, C_MUTED, F_UI);

  /* --------------------------------------------------------- equalizer */
  title(&y, "Equalizer");
  {
    int idx = -1;
    for (int p = 0; p < 6 && idx < 0; p++) {
      int same = 1;
      for (int i = 0; i < NB; i++) same &= c.eq[i] == pre_db[p][i] * 10;
      if (same) idx = p;
    }
    int ni = ui_segmented(ui_id("eqpre", 0), (rect_t){MX, y, CW, 48}, pre_names, 6, idx);
    if (ni >= 0 && ni != idx)
      for (int i = 0; i < NB; i++) c.eq[i] = pre_db[ni][i] * 10;
    y += 58;
  }
  ui_card((rect_t){MX, y, CW, 250});
  eq_faders(y, 250, c.eq);
  y += 250;

  /* -------------------------------------------------------------- tone */
  title(&y, "Tone");
  ui_card((rect_t){MX, y, CW, 96 * 4});
  fmt_db(v, sizeof v, c.bass, 1);
  slider_row("bass", &y, "Bass", v, &c.bass, -120, 120, 5, 1);
  fmt_db(v, sizeof v, c.treble, 1);
  slider_row("treb", &y, "Treble", v, &c.treble, -120, 120, 5, 1);
  fmt_db(v, sizeof v, c.pre, 1);
  slider_row("pre", &y, "Preamp", v, &c.pre, -120, 60, 5, 1);
  if (c.bal == 0) snprintf(v, sizeof v, "Centre");
  else snprintf(v, sizeof v, "%s %d%%", c.bal < 0 ? "Left" : "Right", abs(c.bal));
  slider_row("bal", &y, "Balance", v, &c.bal, -100, 100, 1, 1);

  /* --------------------------------------------------------- listening */
  title(&y, "Listening");
  ui_card((rect_t){MX, y, CW, ROW_H * 2});
  toggle_row("xf", y, IC_MUSIC, C_PURP, "Crossfeed", &c.xfeed, 1);
  toggle_row("mono", y + ROW_H, IC_MUSIC, C_BLUE, "Mono", &c.mono, 0);
  y += ROW_H * 2;
  y += 8;
  y += ui_wrap(MX + 6, y, CW - 12, "Crossfeed blends a little of each side into the other, like speakers in a room: easier on the ears "
                                    "with headphones.", 17, C_MUTED, F_UI);

  /* ----------------------------------------------------------- sources */
  title(&y, "Sources");
  ui_card((rect_t){MX, y, CW, ROW_H * 4});
  toggle_row("bt", y, IC_BLUETOOTH, C_ACC, "Bluetooth receiver", &c.bt, 1);
  snprintf(v, sizeof v, "%s", !c.bt ? "off" : strcmp(s.peer, "-") ? s.peer : "waiting");
  ui_row(ui_id("btst", 0), (rect_t){MX, y + ROW_H, CW, ROW_H}, 0, 0, "Connected", v, 0, 1);
  toggle_row("net", y + ROW_H * 2, IC_WIFI, C_BLUE, "Wi-Fi lossless", &c.net, 1);
  snprintf(v2, sizeof v2, "%s", !c.net ? "off" : strcmp(s.from, "-") ? s.from : "port 4010");
  ui_row(ui_id("netst", 0), (rect_t){MX, y + ROW_H * 3, CW, ROW_H}, 0, 0, "Sender", v2, 0, 0);
  y += ROW_H * 4;
  title(&y, "Buffer");
  {
    static const char *bl[] = {"100 ms", "200 ms", "400 ms", "800 ms"};
    static const int bv[] = {100, 200, 400, 800};
    int idx = -1;
    for (int i = 0; i < 4; i++) if (bv[i] == c.buffer) idx = i;
    int ni = ui_segmented(ui_id("buf", 0), (rect_t){MX, y, CW, 48}, bl, 4, idx);
    if (ni >= 0 && ni != idx) c.buffer = bv[ni];
    y += 48;
  }
  y += 8;
  y += ui_wrap(MX + 6, y, CW - 12,
               "Bluetooth: pair from your phone, the music arrives as SBC and is decoded here. Wi-Fi: a PC on the same network "
               "running Scream sends bit-perfect PCM up to 24-bit / 96 kHz; Wi-Fi wins when both play. A longer buffer rides out "
               "a weak signal.",
               17, C_MUTED, F_UI);
  y += 30;
  content_h = y - y0;

  if (memcmp(&c, &c0, sizeof c)) {
    pthread_mutex_lock(&m);
    C = c;
    touch();
    pthread_mutex_unlock(&m);
  }
}

static void au_enter(void) {
  pthread_mutex_lock(&m);
  active = 1;
  loaded = 0; /* re-read: something else (a script, a reboot) may have changed it */
  if (!started) {
    pthread_t t;
    if (pthread_create(&t, 0, worker, 0) == 0) { pthread_detach(t); started = 1; }
  }
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&m);
}

static void au_leave(void) {
  pthread_mutex_lock(&m);
  active = 0;
  pthread_cond_signal(&cv); /* the worker flushes and saves, then sleeps */
  pthread_mutex_unlock(&m);
}

const app_t APP_AUDIO = {"Audio", "bluetooth · wi-fi · equalizer", 0, au_draw, au_enter, au_leave, 0, 0};

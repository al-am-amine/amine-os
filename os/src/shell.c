/* AL-AM-AMINE shell: the whole user interface (home, status bar, apps). */
#include <dirent.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"
#include "lock.h"
#include "logo.h"
#include "icons.h"
#include "bt.h"
#include "guard.h"
#include "sysui.h"
#include "sd.h"
#include "motion.h"
#include "power.h"
#include "settings.h"
#include "ui.h"

#define BAR 40

/* ------------------------------------------------------------- app stack */

static const app_t *stack[8];
static int depth;
static float trans = 1;     /* 0..1 progress of the last push/pop */
static uint64_t trans_t0;   /* when it started: slow frames may not stretch it */
static int popping;
static const app_t *popped;
/* Transitions slide a photo of the page that leaves (taken once, at the end of
 * the frame that pushed or popped) and draw only the page that stays live:
 * half the work per frame, so the slide keeps the panel's 60 fps. */
static fb_t snap;
static int snap_want, snap_ok;

void app_push(const app_t *a) {
  if (depth && stack[depth - 1] == a) return; /* a double tap must not open it twice */
  if (depth < 8) {
    stack[depth++] = a;
    trans = 0;
    trans_t0 = now_ms();
    popping = 0;
    snap_want = 1;
    snap_ok = 0;
    if (a->enter) a->enter();
  }
  U.focus = 0;
}

void app_pop(void) {
  if (depth <= 1) return;
  popped = stack[--depth];
  if (popped->leave) popped->leave();
  trans = 0;
  trans_t0 = now_ms();
  popping = 1;
  snap_want = 1;
  snap_ok = 0;
  U.focus = 0;
}

void app_home(void) {
  while (depth > 1) {
    const app_t *a = stack[--depth];
    if (a->leave) a->leave();
  }
  trans = 1;
  U.focus = 0;
}

/* ------------------------------------------------------------ status bar */

int read_int(const char *path, int def) {
  FILE *f = fopen(path, "r");
  if (!f) return def;
  int v = def;
  fscanf(f, "%d", &v);
  fclose(f);
  return v;
}

int read_str(const char *path, char *out, int cap) {
  FILE *f = fopen(path, "r");
  out[0] = 0;
  if (!f) return -1;
  if (!fgets(out, cap, f)) out[0] = 0;
  fclose(f);
  int n = strlen(out);
  while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = 0;
  return 0;
}

/* readings are cached: sysfs is read at most every 2 s, not every frame */
static struct { uint64_t at; int cap, chg, link, bt; } sb;

static void status_bar(const char *title) {
  (void)title;
  ui_rtl(ui_lang == LANG_AR); /* whatever direction the page below left behind */
  if (!sb.at || U.t - sb.at > 2000) {
    sb.at = U.t;
    sb.cap = read_int("/sys/class/power_supply/battery/capacity", -1);
    char st[32];
    read_str("/sys/class/power_supply/battery/status", st, sizeof st);
    sb.chg = !strcmp(st, "Charging") || !strcmp(st, "Full");
    pw_battery(sb.cap, sb.chg || !strcmp(st, "Not charging")); /* "Not charging": on a charger, held */
    sb.link = net_link();
    sb.bt = bt_running();
  }
  rect(&U.fb, 0, 0, U.fb.w, BAR, rgb(0, 0, 0));
  char t[32];
  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  strftime(t, sizeof t, "%H:%M", &tm);
  text(&U.fb, F_UI, 22, 16, 9, t, C_TEXT, 255);
  /* battery: rounded glyph + percentage */
  int bx = U.fb.w - 46, by = 12;
  rrect(&U.fb, bx, by, 30, 16, 5, C_MUTED, 255);
  rrect(&U.fb, bx + 2, by + 2, 26, 12, 3, rgb(0, 0, 0), 255);
  int fillw = sb.cap < 0 ? 0 : 22 * sb.cap / 100;
  uint32_t bc = sb.cap >= 0 && sb.cap < 15 && !sb.chg ? C_BAD : sb.chg ? C_GOOD : C_TEXT;
  if (fillw > 0) rrect(&U.fb, bx + 4, by + 4, fillw, 8, 2, bc, 255);
  rrect(&U.fb, bx + 31, by + 5, 3, 6, 1, C_MUTED, 255);
  char pc[16];
  snprintf(pc, sizeof pc, "%d%%", sb.cap < 0 ? 0 : sb.cap);
  int w = text_width(F_UI, 18, pc);
  int x = bx - 8 - w;
  text(&U.fb, F_UI, 18, x, 11, pc, C_TEXT, 255);
  /* connectivity glyphs, right to left */
  x -= 14;
  if (sb.link) { x -= 22; icon_draw(&U.fb, sb.link == 2 ? IC_HOTSPOT : IC_WIFI, x + 11, 20, 20, sb.link == 2 ? C_ACC : C_TEXT, 255); }
  if (sb.bt) { x -= 20; icon_draw(&U.fb, IC_BLUETOOTH, x + 10, 20, 18, C_BLUE, 255); }
  if (lock_has_code() && !decoy_active()) { x -= 20; icon_draw(&U.fb, IC_SHIELD, x + 10, 20, 17, C_MUTED, 255); }
}

/* ---------------------------------------------------------------- header */

void app_header(const char *title) {
  rect(&U.fb, 0, BAR, U.fb.w, 56, C_BG);
  /* back points toward the reading start: left in English, right in Arabic */
  if (ui_button(ui_id("hdr-back", 0), (rect_t){4, BAR + 4, 56, 48}, "‹", B_GHOST)) app_pop(); /* the chevron icon turns round by itself in Arabic */
  text(&U.fb, F_UI, 26, 62, BAR + 14, title, C_TEXT, 255);
  rect(&U.fb, 0, BAR + 55, U.fb.w, 1, C_LINE);
}

rect_t app_body(void) {
  int top = BAR + 56;
  return (rect_t){0, top, U.fb.w, U.fb.h - top - ui_kb_height()};
}

/* ------------------------------------------------------------------ home */

/* Home is drawn from two cached surfaces so scrolling is a memory copy:
 *   bgs   - the whole static backdrop (aurora glow + black body), painted once
 *   tiles - every app tile at its content position, repainted per tile only
 *           while that tile's press animation runs */
static fb_t bgs, tiles;
static float tile_press[32];
#define HOME_TOP (BAR + 166)
#define TILE_H 132
#define TILE_GAP 10

static void paint_backdrop(void) {
  surf_init(&bgs, U.fb.w, U.fb.h);
  bgs.mirror = ui_lang == LANG_AR;
  fill(&bgs, C_BG);
  /* aurora: smooth radial glows (per pixel, computed once), faded into black */
  struct { float x, y, r, k; int c; } g[] = {
      {40, BAR + 20, 230, 0.55f, 0}, {250, BAR - 30, 260, 0.50f, 1}, {470, BAR + 40, 230, 0.55f, 2}};
  const int cr[3][3] = {{40, 140, 255}, {100, 110, 255}, {40, 200, 230}};
  for (int y = BAR; y < HOME_TOP; y++) {
    float fade = 1.0f - (float)(y - BAR) / (HOME_TOP - BAR);
    fade *= fade;
    for (int x = 0; x < bgs.w; x++) {
      float r = 8, gg = 10, b = 14;
      for (int k = 0; k < 3; k++) {
        float dx = x - g[k].x, dy = y - g[k].y, d2 = (dx * dx + dy * dy) / (g[k].r * g[k].r);
        if (d2 >= 1) continue;
        float w = (1 - d2) * (1 - d2) * g[k].k * fade;
        r += cr[g[k].c][0] * w * 0.2f;
        gg += cr[g[k].c][1] * w * 0.2f;
        b += cr[g[k].c][2] * w * 0.2f;
      }
      /* ordered dither hides 8-bit banding in the dark gradient */
      float dth = (((x ^ y) & 3) - 1.5f) * 0.5f;
      int R = (int)(r + dth), G = (int)(gg + dth), B = (int)(b + dth);
      bgs.back[(size_t)y * bgs.w + x] = rgb(R > 255 ? 255 : R < 0 ? 0 : R, G > 255 ? 255 : G < 0 ? 0 : G, B > 255 ? 255 : B < 0 ? 0 : B);
    }
  }
  rect(&bgs, 24, BAR + 156, bgs.w - 48, 1, C_LINE);
  logo_draw(&bgs, bgs.w - 70, BAR + 70, 38, 1, 0.25f); /* the mark, painted once into the cached backdrop */
}

static rect_t tile_rect(int i, int w) {
  int col = i % 2, row = i / 2, tw = (w - TILE_GAP * 3) / 2;
  return (rect_t){TILE_GAP + col * (tw + TILE_GAP), TILE_GAP + row * (TILE_H + TILE_GAP), tw, TILE_H};
}

static void paint_tile(const app_t *a, int i, float press) {
  rect_t r = tile_rect(i, tiles.w);
  rect(&tiles, r.x - 4, r.y - 4, r.w + 8, r.h + 8, C_BG);
  ui_tile_paint(&tiles, r, a->name, a->sub, a->tint, a->tint2 ? a->tint2 : a->tint, press);
}

static void home_draw(void) {
  int n = 0;
  const app_t **apps = app_list(&n);
  int rows = (n + 1) / 2, content_h = rows * (TILE_H + TILE_GAP) + TILE_GAP;
  if (!bgs.back) paint_backdrop();
  if (!tiles.back) {
    surf_init(&tiles, U.fb.w, content_h);
    tiles.mirror = ui_lang == LANG_AR;
    fill(&tiles, C_BG);
    for (int i = 0; i < n; i++) paint_tile(apps[i], i, 0);
  }
  blit(&U.fb, &bgs, 0, BAR, 0, BAR, U.fb.w, U.fb.h - BAR);

  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  char t[32], d[64];
  strftime(t, sizeof t, "%H:%M", &tm);
  fmt_date(d, sizeof d, &tm);
  text(&U.fb, F_LIGHT, 76, 22, BAR + 14, t, C_TEXT, 255);
  text(&U.fb, F_UI, 20, 26, BAR + 104, d, C_MUTED, 255);
  text(&U.fb, F_MONO, 15, 26, BAR + 132, "AL-AM-AMINE", C_ACC, 255);

  rect_t body = {0, HOME_TOP, U.fb.w, U.fb.h - HOME_TOP};
  clip(&U.fb, body.x, body.y, body.w, body.h);
  unsigned sid = ui_id("home", 0);
  int off = ui_scroll_ex(sid, body, content_h, 0);
  for (int i = 0; i < n && i < 32; i++) { /* input first, then repaint only what changed */
    rect_t r = tile_rect(i, U.fb.w);
    r.y += body.y - off;
    float p;
    if (ui_tile_logic(ui_id(apps[i]->name, i), r, &p)) app_push(apps[i]);
    if (p != tile_press[i]) { tile_press[i] = p; paint_tile(apps[i], i, p); }
  }
  blit(&U.fb, &tiles, 0, off, 0, body.y, U.fb.w, body.h);
  if (off < 0) rect(&U.fb, 0, body.y, U.fb.w, -off, C_BG);  /* rubber band gaps */
  int bottom = content_h - off;
  if (bottom < body.h) rect(&U.fb, 0, body.y + bottom, U.fb.w, body.h - bottom, C_BG);
  ui_scroll_bar(sid, body, content_h);
}

static const app_t home_app = {"Home", "", 0, home_draw, 0, 0};

/* change the interface language now: strings, direction, cached pictures */
void i18n_set(int lang) {
  ui_lang = lang == LANG_AR ? LANG_AR : LANG_EN;
  if (bgs.back) surf_free(&bgs);
  if (tiles.back) surf_free(&tiles);
  memset(tile_press, 0, sizeof tile_press);
  ui_rtl(ui_lang == LANG_AR);
}

/* Android 4.1 ships zoneinfo.idx/.dat (old format) that bionic can't read:
 * look up the zone's raw UTC offset there and export a POSIX TZ string. */
static void set_timezone(void) {
  char tz[64];
  if (read_str("/data/property/persist.sys.timezone", tz, sizeof tz) || !tz[0]) return;
  FILE *f = fopen("/system/usr/share/zoneinfo/zoneinfo.idx", "rb");
  unsigned char e[52];
  while (f && fread(e, 1, 52, f) == 52) {
    if (strncmp((char *)e, tz, 40)) continue;
    int off = (int)((unsigned)e[48] << 24 | e[49] << 16 | e[50] << 8 | e[51]) / 1000; /* stored in ms */
    char posix[32];
    int h = off / 3600, m = (off < 0 ? -off : off) / 60 % 60;
    snprintf(posix, sizeof posix, "LT%+d:%02d", -h, m); /* POSIX sign is inverted */
    setenv("TZ", posix, 1);
    break;
  }
  if (f) fclose(f);
  tzset();
}

/* The boot splash keeps animating until our first frame is ready, so the
 * screen never goes dark between them (boot.sh used to stop it first). */
static void stop_splash(void) {
  DIR *d = opendir("/proc");
  struct dirent *e;
  while (d && (e = readdir(d))) {
    if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
    char p[48], c[32] = "";
    snprintf(p, sizeof p, "/proc/%s/cmdline", e->d_name);
    FILE *f = fopen(p, "r");
    if (!f) continue;
    size_t n = fread(c, 1, sizeof c - 1, f);
    fclose(f);
    c[n] = 0;
    if (!strcmp(c, "/sbin/alm-splash")) kill(atoi(e->d_name), SIGTERM);
  }
  if (d) closedir(d);
  unlink("/data/alm/init.tries"); /* the UI is up: alm-init counts this boot as good */
}

/* ------------------------------------------------------------------ main */

/* live page restricted to the strip [0, w) that is still visible */
static void draw_app_clipped(const app_t *a, int ox, int w) {
  clip_reset(&U.fb);
  U.fb.ox = ox;
  clip(&U.fb, -ox, BAR, w, U.fb.h - BAR);
  if (a != &home_app) rect(&U.fb, -ox, BAR, w, U.fb.h - BAR, C_BG);
  a->draw();
  clip_reset(&U.fb);
}

static void draw_app(const app_t *a, int ox, int dim) {
  U.fb.ox = ox;
  clip_reset(&U.fb);
  U.fb.ox = ox;
  clip(&U.fb, 0, BAR, U.fb.w, U.fb.h - BAR);
  if (a != &home_app) rect(&U.fb, 0, BAR, U.fb.w, U.fb.h - BAR, C_BG);
  a->draw();
  clip_reset(&U.fb);
  if (dim > 0) rect_a(&U.fb, 0, BAR, U.fb.w, U.fb.h - BAR, rgb(0, 0, 0), dim);
}

/* Power: the CPU idles at its lowest clock while the screen is off and scales
 * on demand while it is on. Picks the best governor this kernel offers. */
static void set_governor(int screen_on) {
  const char *base = "/sys/devices/system/cpu/cpu0/cpufreq/";
  char avail[256] = "", path[128];
  snprintf(path, sizeof path, "%sscaling_available_governors", base);
  FILE *f = fopen(path, "r");
  if (!f) return;
  fgets(avail, sizeof avail, f);
  fclose(f);
  static const char *on_pref[] = {"interactive", "ondemand", "conservative", 0};
  static const char *off_pref[] = {"powersave", "conservative", 0};
  const char **pref = screen_on ? on_pref : off_pref;
  for (int i = 0; pref[i]; i++)
    if (strstr(avail, pref[i])) {
      snprintf(path, sizeof path, "%sscaling_governor", base);
      f = fopen(path, "w");
      if (f) { fputs(pref[i], f); fclose(f); }
      return;
    }
}

/* USB lock: while the screen is locked (or the decoy is up) the phone offers
 * no adb, so a cable gives an intruder nothing. Needs S.usb_lock. */
static void usb_guard(int locked) {
  static int state = -1;
  int want = S.adb && !(S.usb_lock && locked);
  if (want == state) return;
  state = want;
  system(want ? "setprop ctl.start adbd" : "setprop ctl.stop adbd");
}

static void draw_apps(void) {
  if (U.key == K_BACK) {
    const app_t *cur = stack[depth - 1];
    if (U.focus) U.focus = 0;
    else if (!(cur->back && cur->back())) app_pop();
  } else if (U.key == K_HOME) app_home();
  float e = ease_out(trans);
  const app_t *top = stack[depth - 1];
  int W = U.fb.w, H = U.fb.h - BAR;
  if (trans < 1 && snap_ok && !popping && depth > 1) {
    /* the old page (darkened photo) drifts left under the new live page */
    int ox = (int)(-e * W * 0.25f), nx = (int)((1 - e) * W);
    if (nx > 0) blit(&U.fb, &snap, -ox, BAR, 0, BAR, nx, H);
    draw_app(top, nx, 0);
  } else if (trans < 1 && snap_ok && popping) {
    /* the closed page (photo) slides right over the live page below */
    int px = (int)(e * W), ux = (int)(-(1 - e) * W * 0.25f);
    U.fb.ox = 0;
    clip_reset(&U.fb);
    clip(&U.fb, 0, BAR, px, H);
    if (px > 0) draw_app_clipped(top, ux, px);
    if (px < W) blit(&U.fb, &snap, 0, BAR, px, BAR, W - px, H);
  } else if (trans < 1 && !snap_ok) {
    draw_app(popping ? popped : stack[depth - 2 >= 0 ? depth - 2 : 0], 0, 0); /* the frame the photo is taken */
  } else if (trans < 1 && !popping && depth > 1) {
    draw_app(stack[depth - 2], (int)(-e * U.fb.w * 0.25f), (int)(e * 140));
    draw_app(top, (int)((1 - e) * U.fb.w), 0);
  } else if (trans < 1 && popping) {
    draw_app(top, (int)(-(1 - e) * U.fb.w * 0.25f), (int)((1 - e) * 140));
    draw_app(popped, (int)(e * U.fb.w), 0);
  } else {
    draw_app(top, 0, 0);
  }
  U.fb.ox = 0;
  clip_reset(&U.fb);
}

int main(void) {
  uint64_t t_start = now_ms();
  umask(077); /* init hands us umask 0: every file we create (lock counter, settings, logs) stays private */
  set_timezone();
  settings_load();
  if (ui_init()) return 1;
  ui_lang = S.lang == LANG_AR ? LANG_AR : LANG_EN;
  i18n_init();
  font_load(F_UI, "/res/fonts/Roboto-Regular.ttf");
  font_load(F_MONO, "/res/fonts/DroidSansMono.ttf");
  font_load(F_LIGHT, "/res/fonts/Roboto-Light.ttf");
  /* world scripts and symbols: loaded once, searched only for characters Roboto lacks */
  static const char *fall[] = {"DroidSans.ttf", "GS45_Arab_AndroidOS.ttf", "DroidSansHebrew-Regular.ttf", "GS_Thai_111220.ttf",
                               "SamsungDevanagari.ttf", "DroidSansArmenian.ttf", "DroidSansGeorgian.ttf",
                               "DroidSansEthiopic-Regular.ttf", "AndroidEmoji.ttf", "DroidSansFallback.ttf"};
  for (int i = 0; i < 10; i++) {
    char p[96];
    snprintf(p, sizeof p, "/system/fonts/%s", fall[i]);
    font_fallback(p);
  }
  uint64_t t_fonts = now_ms();
  fb_backlight(S.brightness);
  apps_init();
  stack[depth++] = &home_app;
  lock_init(); /* boots locked (or into first-run passcode setup) */
  set_governor(1);
  net_autostart();
  guard_init();
  sd_init();
  audio_autostart(); /* the Bluetooth / Wi-Fi sound receiver */
  usb_guard(1);
  pw_init();
  int was_on = 1, was_locked = 1;
  uint64_t off_at = 0;
  for (;;) {
    static int started;
    int busy = !started || U.animating || trans < 1 || (U.down && U.moved); /* the first frame at once (it used to
                                                    wait out the 1 s idle poll); a moving finger: frames at the panel rate */
    ui_wait(busy ? 0 : U.wake_ms ? U.wake_ms : 1000); /* animating: the flip thread paces us at the panel rate */
    started = 1;
    if (!U.screen_on) {
      if (was_on) {
        was_on = 0;
        off_at = boot_ms(); /* counts time spent suspended: the re-lock delay must too */
        vault_app_lock();
        set_governor(0);
        if (decoy_active()) { decoy_stop(); lock_now(); } /* the decoy never survives a screen-off */
        motion_enable(0);
      }
      /* Power: the panel stays ready for 10 s so a quick re-wake is instant,
       * then early suspend powers down the panel, touch, sensor and memory
       * clock, and the SoC sleeps unless work must go on in the dark. */
      uint64_t off_for = boot_ms() - off_at;
      if (off_for < 10000) {
        ui_hold_awake(0); /* state "on" keeps it up until then */
        U.off_wait_ms = (int)(10000 - off_for) + 20;
      } else {
        int dark_work = net_mode() == 2 || term_busy(); /* hotspot clients, a running command */
        ui_hold_awake(dark_work); /* taken before asking for sleep, never after */
        pw_sleep();
        U.off_wait_ms = dark_work ? 30000 : -1; /* re-check while held; else sleep until a key */
      }
      continue;
    }
    if (!was_on) { /* woke up: re-lock if it was off long enough */
      was_on = 1;
      U.off_wait_ms = -1;
      ui_hold_awake(0);
      set_governor(1);
      if (boot_ms() - off_at >= (uint64_t)S.lock_after_s * 1000) lock_now();
    }
    uint64_t idle_ms = (uint64_t)S.screen_off_s * 1000;
    if (now_ms() - U.last_input > idle_ms) { ui_screen(0); continue; }
    ui_begin();
    if (trans < 1) {
      /* at most one panel period per frame: a slow first frame (the photo,
       * the new page's first draw) delays the slide instead of making it jump */
      trans += (U.dt > 17 ? 16.667f : (float)U.dt) / 230.0f;
      if (trans > 1 || now_ms() - trans_t0 > 320) trans = 1; /* touches wait at most 320 ms, however slow the page */
      if (getenv("ALM_TRACE")) fprintf(stderr, "trans %.3f dt=%llu snap=%d\n", trans, (unsigned long long)U.dt, snap_ok);
      U.pressed = U.released = 0; /* no input during transitions */
    }
    /* motion lock: sensor on only while unlocked with the screen on */
    motion_enable(S.motion_lock && !lock_active() && !decoy_active());
    if (motion_fired() && !lock_active() && S.motion_lock) {
      vault_app_lock();
      lock_now();
    }
    int locked = lock_active();
    if (locked != was_locked) {
      was_locked = locked;
      usb_guard(locked || decoy_active());
      if (!locked && !decoy_active()) { /* the owner is back: tell them what happened */
        int n = guard_unseen();
        if (n > 0) {
          char m[192];
          snprintf(m, sizeof m, tr("Intrusion attempts while locked: %d - see Settings > Security"), n);
          ui_toast(m);
          guard_seen();
        }
      }
    }
    /* a system overlay (power menu, quick panel) takes the touches and keys */
    int sys = sysui_active();
    int sk = U.key, sp = U.pressed, sr = U.released, sd = U.down;
    if (sys) { U.key = K_NONE; U.pressed = U.released = U.down = 0; }
    static int first = 1;
    if (first) { /* startup cost, one line per start */
      first = 0;
      stop_splash();
      fprintf(stderr, "alm-shell: fonts %llu ms, first frame %llu ms\n", (unsigned long long)(t_fonts - t_start),
              (unsigned long long)(now_ms() - t_start));
    }
    if (sysui_boot_active()) {
      sysui_boot_draw();
      ui_end();
      continue;
    }
    if (lock_active()) {
      if (lock_sliding()) {
        int k = U.key;
        U.key = K_NONE;
        if (decoy_active()) decoy_draw(); else draw_apps();
        U.key = k;
        status_bar(NULL);
      }
      lock_draw();
    } else if (decoy_active()) {
      decoy_draw();
      status_bar(NULL);
    } else {
      draw_apps();
      status_bar(NULL);
    }
    if (snap_want) { /* photo of the page that leaves; darkened when it goes under */
      if (!snap.back) surf_init(&snap, U.fb.w, U.fb.h);
      size_t n = (size_t)U.fb.w * U.fb.h;
      if (popping) memcpy(snap.back, U.fb.back, n * 4);
      else
        for (size_t i = 0; i < n; i++) { uint32_t p = U.fb.back[i]; snap.back[i] = (p >> 1 & 0x7f7f7f) + (p >> 2 & 0x3f3f3f) | 0xff000000; }
      snap_want = 0;
      snap_ok = 1;
    }
    if (sys) { U.key = sk; U.pressed = sp; U.released = sr; U.down = sd; }
    sysui_frame(!lock_active());
    if (sysui_shot_pending && !sysui_active()) sysui_take_shot();
    ui_end();
  }
}

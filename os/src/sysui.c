/* System layer drawn above everything: the power menu (hold Power), the quick
 * panel (Menu key), the brightness HUD (volume keys) and screenshots
 * (Power + Volume down). It sees each frame's leftover hardware key, after the
 * app had its chance to use it. */
#include <stdio.h>
#include <string.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"
#include "bt.h"
#include "guard.h"
#include "icons.h"
#include "lock.h"
#include "haptics.h"
#include "logo.h"
#include "settings.h"
#include "sysui.h"

enum { O_NONE, O_POWER, O_PANEL };
static int overlay, closing, acting;
static float oa;            /* overlay animation 0..1 */
static uint64_t hud_t, act_t, vhud_t;
static int vhud_pct, vhud_mute;
static const char *act_msg;
static int act_kind;        /* 1 power off, 2 restart, 3 rescue */

int sysui_active(void) { return overlay != O_NONE || oa > 0.01f || acting; }

static void open_overlay(int o) { overlay = o; closing = 0; U.focus = 0; }
static void close_overlay(void) { closing = 1; }

/* ---------------------------------------------------------- screenshot */
int sysui_shot_pending;
void sysui_take_shot(void) {
  sysui_shot_pending = 0;
  char dir[] = "/data/alm/home/photos", path[96];
  mkdir("/data/alm/home", 0700);
  mkdir(dir, 0700);
  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  strftime(path, sizeof path, "/data/alm/home/photos/screen-%Y%m%d-%H%M%S.bmp", &tm);
  FILE *f = fopen(path, "wb");
  if (!f) { ui_toast("Screenshot failed"); return; }
  int w = U.fb.w, h = U.fb.h, row = w * 3, pad = (4 - row % 4) % 4, size = 54 + (row + pad) * h;
  unsigned char hd[54] = {'B', 'M'};
  hd[2] = size; hd[3] = size >> 8; hd[4] = size >> 16; hd[5] = size >> 24;
  hd[10] = 54; hd[14] = 40;
  hd[18] = w; hd[19] = w >> 8; hd[22] = h; hd[23] = h >> 8;
  hd[26] = 1; hd[28] = 24;
  fwrite(hd, 1, 54, f);
  unsigned char line[480 * 3 + 4] = {0};
  for (int y = h - 1; y >= 0; y--) {
    const uint32_t *p = U.fb.back + (size_t)y * w;
    for (int x = 0; x < w && x < 480; x++) { /* rgb() keeps R in the low byte */
      line[x * 3 + 0] = p[x] >> 16; line[x * 3 + 1] = p[x] >> 8; line[x * 3 + 2] = p[x];
    }
    fwrite(line, 1, row + pad, f);
  }
  fclose(f);
  ui_toast("Screenshot saved to photos");
}

/* -------------------------------------------------------------- actions */
static void do_action(void) {
  sync();
  if (act_kind == 1) reboot(RB_POWER_OFF);
  else if (act_kind == 2) reboot(RB_AUTOBOOT);
  else if (act_kind == 3) syscall(__NR_reboot, 0xfee1dead, 672274793, 0xA1B2C3D4, "recovery");
  acting = 0; /* only reached if the kernel refused */
  ui_toast("The phone refused to power down");
}

static void start_action(int kind, const char *msg) {
  acting = 1;
  act_kind = kind;
  act_msg = msg;
  act_t = U.t;
  overlay = O_NONE;
  oa = 0;
}

/* a big tappable row inside an overlay card */
static int big_row(unsigned id, rect_t r, int icon, uint32_t tint, const char *t, const char *sub) {
  int clicked = 0;
  if (U.pressed && ui_hit(r) && !U.active && oa > 0.9f) U.active = id;
  int held = U.active == id && U.down && ui_hit(r) && !U.moved;
  if (U.released && U.active == id) { clicked = ui_hit(r) && !U.moved; U.active = 0; }
  rrect(&U.fb, r.x, r.y, r.w, r.h, 16, held ? rgb(46, 56, 74) : rgb(28, 35, 46), 255);
  rrect(&U.fb, r.x + 12, r.y + (r.h - 44) / 2, 44, 44, 13, tint, 255);
  icon_draw(&U.fb, icon, r.x + 34, r.y + r.h / 2, 24, rgb(255, 255, 255), 255);
  text(&U.fb, F_UI, 22, r.x + 70, r.y + (sub ? 12 : (r.h - 24) / 2), t, C_TEXT, 255);
  if (sub) text(&U.fb, F_UI, 16, r.x + 70, r.y + 40, sub, C_MUTED, 255);
  return clicked;
}

static void power_menu(void) {
  int locked = lock_active() || decoy_active();
  int n = locked ? 2 : 4, rh = 72, gap = 10;
  int ch = 96 + n * (rh + gap);
  int y0 = (U.fb.h - ch) / 2 + (int)((1 - ease_out(oa)) * 60);
  rrect(&U.fb, 16, y0, U.fb.w - 32, ch, 24, rgb(17, 21, 28), (int)(oa * 250));
  rect_a(&U.fb, 40, y0, U.fb.w - 80, 1, C_LINE, (int)(oa * 255));
  if (!decoy_active()) logo_draw(&U.fb, 58, y0 + 46, 20, 1, oa);
  text(&U.fb, F_UI, 24, decoy_active() ? 36 : 90, y0 + 22, decoy_active() ? "Power" : "AL-AM-AMINE", C_TEXT, (int)(oa * 255));
  text(&U.fb, F_UI, 16, decoy_active() ? 36 : 90, y0 + 50, "Choose what the phone should do", C_MUTED, (int)(oa * 255));
  int y = y0 + 88;
  rect_t r = {28, y, U.fb.w - 56, rh};
  if (!locked) {
    if (big_row(ui_id("pm-l", 0), r, IC_LOCK, C_PURP, "Lock now", "Screen off, code needed")) {
      overlay = O_NONE; oa = 0;
      vault_app_lock();
      lock_now();
    }
    r.y += rh + gap;
  }
  if (big_row(ui_id("pm-r", 0), r, IC_POWER, C_BLUE, "Restart", "Boot AL-AM-AMINE again"))
    start_action(2, "Restarting...");
  r.y += rh + gap;
  if (big_row(ui_id("pm-o", 0), r, IC_POWER, C_BAD, "Power off", "Turn the phone off"))
    start_action(1, "Shutting down...");
  r.y += rh + gap;
  if (!locked && big_row(ui_id("pm-x", 0), r, IC_SHIELD, C_WARN, "Rescue mode", "Stock Android, for repairs"))
    start_action(3, "Starting rescue mode...");
}

/* ----------------------------------------------------------- quick panel */
static int tile(unsigned id, rect_t r, int icon, const char *t, int on) {
  int clicked = 0;
  if (U.pressed && ui_hit(r) && !U.active && oa > 0.9f) U.active = id;
  int held = U.active == id && U.down && ui_hit(r) && !U.moved;
  if (U.released && U.active == id) { clicked = ui_hit(r) && !U.moved; U.active = 0; }
  if (on) rrect(&U.fb, r.x, r.y, r.w, r.h, 18, C_ACC, 255);
  else rrect(&U.fb, r.x, r.y, r.w, r.h, 18, held ? rgb(48, 58, 76) : rgb(30, 37, 49), 255);
  if (held && on) rrect(&U.fb, r.x, r.y, r.w, r.h, 18, rgb(255, 255, 255), 40);
  uint32_t ink = on ? rgb(4, 14, 30) : C_TEXT;
  icon_draw(&U.fb, icon, r.x + r.w / 2, r.y + 30, 26, ink, 255);
  int tw = text_width(F_UI, 17, t);
  text(&U.fb, F_UI, 17, r.x + (r.w - tw) / 2, r.y + r.h - 26, t, ink, 255);
  return clicked;
}

static void quick_panel(void) {
  int ph = 330, y0 = 40 - (int)((1 - ease_out(oa)) * (ph + 40));
  rrect(&U.fb, 0, y0 - 24, U.fb.w, ph + 24, 26, rgb(17, 21, 28), 252);
  rect(&U.fb, 30, y0 + ph - 1, U.fb.w - 60, 1, C_LINE);
  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  char t[16], d[40];
  strftime(t, sizeof t, "%H:%M", &tm);
  fmt_date(d, sizeof d, &tm);
  text(&U.fb, F_LIGHT, 38, 20, y0 + 10, t, C_TEXT, 255);
  text(&U.fb, F_UI, 17, 22, y0 + 58, d, C_MUTED, 255);
  int gw = (U.fb.w - 20 * 2 - 3 * 10) / 4, gy = y0 + 90;
  int link = net_link();
  if (tile(ui_id("qp-w", 0), (rect_t){20, gy, gw, 90}, IC_WIFI, "Wi-Fi", link == 1 || net_mode() == 1))
    net_set_mode(net_mode() == 1 ? 0 : 1);
  if (tile(ui_id("qp-h", 0), (rect_t){20 + (gw + 10), gy, gw, 90}, IC_HOTSPOT, "Hotspot", net_mode() == 2))
    net_set_mode(net_mode() == 2 ? 1 : 2);
  int bton = bt_running();
  if (tile(ui_id("qp-b", 0), (rect_t){20 + 2 * (gw + 10), gy, gw, 90}, IC_BLUETOOTH, "Bluetooth", S.bt)) {
    S.bt = !S.bt;
    bt_power(S.bt);
    settings_save();
    ui_toast(S.bt ? "Bluetooth starting" : "Bluetooth off");
  }
  (void)bton;
  if (tile(ui_id("qp-s", 0), (rect_t){20 + 3 * (gw + 10), gy, gw, 90}, IC_CAMERA, "Screenshot", 0)) {
    overlay = O_NONE; oa = 0; /* capture the screen without the panel */
    hud_t = 0;
    sysui_shot_pending = 1;
  }
  /* brightness */
  int by = gy + 112;
  icon_draw(&U.fb, IC_SUN, 34, by + 14, 22, C_ACC, 255);
  rect_t tr = {64, by, U.fb.w - 64 - 30, 28};
  unsigned id = ui_id("qp-br", 0);
  rect_t hit = {tr.x - 14, tr.y - 12, tr.w + 28, tr.h + 24};
  if (U.pressed && ui_hit(hit) && oa > 0.9f) U.active = id;
  if (U.active == id && U.down) {
    int x = U.px - tr.x;
    int v = 8 + (255 - 8) * (x < 0 ? 0 : x > tr.w ? tr.w : x) / tr.w;
    if (v != S.brightness) { S.brightness = v; fb_backlight(v); }
  }
  if (U.released && U.active == id) { U.active = 0; settings_save(); }
  int fw = (S.brightness - 8) * tr.w / (255 - 8);
  rrect(&U.fb, tr.x, tr.y + 11, tr.w, 6, 3, C_CARD2, 255);
  rrect(&U.fb, tr.x, tr.y + 11, fw > 6 ? fw : 6, 6, 3, C_ACC, 255);
  circle(&U.fb, tr.x + fw, tr.y + 14, 13, C_TEXT, 255);
  /* bottom row: lock + power */
  int ry = by + 54, rw = (U.fb.w - 50) / 2;
  if (ui_button(ui_id("qp-lk", 0), (rect_t){20, ry, rw, 50}, "Lock now", B_NORMAL)) {
    overlay = O_NONE; oa = 0;
    vault_app_lock();
    lock_now();
  }
  if (ui_button(ui_id("qp-pw", 0), (rect_t){30 + rw, ry, rw, 50}, "Power...", B_ACCENT)) open_overlay(O_POWER);
  /* handle */
  rrect(&U.fb, U.fb.w / 2 - 24, y0 + ph - 14, 48, 5, 2, rgb(120, 116, 140), 255);
  /* tapping below the panel closes it */
  if (U.released && U.py > y0 + ph && !U.active) close_overlay();
}

/* --------------------------------------------------------------- frame */
void sysui_frame(int unlocked) {
  int k = U.key;
  /* hardware keys the app below did not use */
  if (k == K_PWRMENU && !acting) { open_overlay(O_POWER); U.key = K_NONE; }
  else if (k == K_SHOT) { sysui_shot_pending = 1; U.key = K_NONE; }
  else if (k == K_MENU && !acting) {
    if (overlay == O_PANEL) close_overlay();
    else if (unlocked && !decoy_active()) open_overlay(O_PANEL);
    U.key = K_NONE;
  } else if ((k == K_VOLUP || k == K_VOLDN) && overlay == O_NONE) {
    int moved = audio_vol_step(k == K_VOLUP);
    hap(moved ? HAP_TICK : HAP_BOUND); /* a tick per notch, a firmer bump at the end */
    vhud_pct = audio_vol_pct();
    vhud_mute = audio_vol_muted();
    vhud_t = U.t; hud_t = 0;
    U.key = K_NONE;
  } else if (k == K_MUTE && overlay == O_NONE) {
    vhud_mute = audio_vol_mute_toggle();
    vhud_pct = audio_vol_pct();
    vhud_t = U.t; hud_t = 0;
    hap(HAP_TOGGLE);
    U.key = K_NONE;
  } else if (k == K_BRIGHT && overlay == O_NONE) {
    /* Power + Vol+ cycles the backlight through three levels */
    static const int lv[3] = {40, 128, 230};
    int cur = 0;
    for (int i = 0; i < 3; i++) if (S.brightness >= lv[i]) cur = i;
    S.brightness = lv[(cur + 1) % 3];
    fb_backlight(S.brightness);
    hap(HAP_TICK);
    hud_t = U.t; vhud_t = 0;
    U.key = K_NONE;
  } else if (k == K_BACK && overlay != O_NONE) { close_overlay(); U.key = K_NONE; }
  else if (k == K_HOME && overlay != O_NONE) { close_overlay(); }

  /* brightness HUD */
  if (hud_t && U.t - hud_t < 1600) {
    float a = U.t - hud_t < 1300 ? 1 : (1600 - (U.t - hud_t)) / 300.0f;
    int w = 260, x = (U.fb.w - w) / 2, y = U.fb.h - 140;
    rrect(&U.fb, x, y, w, 56, 28, rgb(24, 22, 36), (int)(a * 240));
    icon_draw(&U.fb, IC_SUN, x + 30, y + 28, 22, C_ACC, (int)(a * 255));
    int tw = w - 90, fw = (S.brightness - 8) * tw / (255 - 8);
    rrect(&U.fb, x + 56, y + 25, tw, 6, 3, C_CARD2, (int)(a * 255));
    rrect(&U.fb, x + 56, y + 25, fw > 6 ? fw : 6, 6, 3, C_ACC, (int)(a * 255));
    U.animating = 1;
  } else if (hud_t) { hud_t = 0; settings_save(); }

  /* volume HUD: same shape as brightness, a music glyph and the level */
  if (vhud_t && U.t - vhud_t < 1600) {
    float a = U.t - vhud_t < 1300 ? 1 : (1600 - (U.t - vhud_t)) / 300.0f;
    int w = 260, x = (U.fb.w - w) / 2, y = U.fb.h - 140;
    rrect(&U.fb, x, y, w, 56, 28, rgb(24, 22, 36), (int)(a * 240));
    uint32_t ic = vhud_mute ? C_MUTED : C_ACC;
    icon_draw(&U.fb, IC_MUSIC, x + 30, y + 28, 22, ic, (int)(a * 255));
    if (vhud_mute) rect_a(&U.fb, x + 18, y + 27, 24, 2, C_BAD, (int)(a * 255)); /* a slash = muted */
    int tw = w - 90, fw = vhud_mute ? 0 : vhud_pct * tw / 100;
    rrect(&U.fb, x + 56, y + 25, tw, 6, 3, C_CARD2, (int)(a * 255));
    if (fw > 0) rrect(&U.fb, x + 56, y + 25, fw > 6 ? fw : 6, 6, 3, ic, (int)(a * 255));
    U.animating = 1;
  } else if (vhud_t) { vhud_t = 0; audio_vol_save(); }

  /* overlays */
  oa = ui_anim(ui_id("sysui", 0), overlay != O_NONE && !closing ? 1 : 0, 12);
  if (closing && oa < 0.02f) { overlay = O_NONE; closing = 0; }
  if (overlay != O_NONE || oa > 0.01f) {
    clip_reset(&U.fb);
    rect_a(&U.fb, 0, 0, U.fb.w, U.fb.h, rgb(0, 0, 0), (int)(oa * 170));
    if (overlay == O_POWER) {
      power_menu();
      if (U.released && !U.active && oa > 0.9f) { /* tap outside the card */
        int locked = lock_active() || decoy_active();
        int ch = 96 + (locked ? 2 : 4) * 82, y0 = (U.fb.h - ch) / 2;
        if (U.py < y0 || U.py > y0 + ch) close_overlay();
      }
    } else if (overlay == O_PANEL) quick_panel();
    if (oa > 0.01f && oa < 0.99f) U.animating = 1;
  }

  /* power action: a short goodbye, then the kernel call */
  if (acting) {
    float t = (U.t - act_t) / 900.0f;
    rect(&U.fb, 0, 0, U.fb.w, U.fb.h, rgb(4, 5, 8));
    float a = t < 1 ? t : 1;
    if (!decoy_active()) logo_draw(&U.fb, U.fb.w / 2, U.fb.h / 2 - 30, 46, 1, 1 - a * 0.6f);
    text_center(&U.fb, F_UI, 21, U.fb.h / 2 + 50, act_msg, C_MUTED, 255);
    U.animating = 1;
    if (t > 1.1f) do_action();
  }
}

/* ------------------------------------------------------------- boot screen
 * Once per power-on, before the lock: the logo and a quick system check,
 * each line ticking in, then the lock screen fades in. */
#include <sys/statfs.h>
static int boot_state = -1; /* -1 undecided, 1 running, 0 done */
static char boot_line[6][128]; /* translated lines: Arabic letters take 2 bytes each */
static int boot_ok[6];

int sysui_boot_active(void) {
  if (boot_state < 0) {
    boot_state = access("/tmp/alm/booted", F_OK) != 0;
    if (boot_state) {
      FILE *f = fopen("/tmp/alm/booted", "w");
      if (f) fclose(f);
      snprintf(boot_line[0], sizeof boot_line[0], lock_has_code() ? (S.guard ? "Lock and intruder trap armed" : "Screen lock armed") : "No screen lock set");
      boot_ok[0] = lock_has_code();
      int kali = access("/data/alm/kali.where", F_OK) == 0;
      snprintf(boot_line[1], sizeof boot_line[1], kali ? "Kali Linux root ready" : "Kali Linux not installed");
      boot_ok[1] = kali;
      snprintf(boot_line[2], sizeof boot_line[2], !S.wifi ? "Wi-Fi off" : S.wifi_mode ? "Hotspot starting" : "Wi-Fi connecting");
      boot_ok[2] = S.wifi;
      snprintf(boot_line[3], sizeof boot_line[3], S.bt ? "Bluetooth keyboard starting" : "Bluetooth off");
      boot_ok[3] = S.bt;
      char sw[256] = "";
      FILE *z = fopen("/proc/swaps", "r");
      if (z) { fread(sw, 1, sizeof sw - 1, z); fclose(z); }
      long mem = sysconf(_SC_PHYS_PAGES) * (sysconf(_SC_PAGESIZE) / 1024) / 1024;
      snprintf(boot_line[4], sizeof boot_line[4], strstr(sw, "zram") ? tr("Memory %ld MB + 160 MB compressed") : tr("Memory %ld MB"), mem);
      boot_ok[4] = 1;
      struct statfs fs;
      long freemb = statfs("/data", &fs) == 0 ? (long)((unsigned long long)fs.f_bavail * fs.f_bsize >> 20) : -1;
      snprintf(boot_line[5], sizeof boot_line[5], tr("Storage %ld MB free"), freemb);
      boot_ok[5] = freemb > 200;
    }
  }
  return boot_state == 1;
}

/* The boot screen picks up the splash exactly where it stops (same backdrop,
 * mark and name, same place and size), then the mark and name glide up and
 * shrink into the system check while the backdrop dims: one continuous motion
 * from power-on to the lock, never a cut. */
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }

/* Light added over the picture: src (a mark drawn on black) scaled by sc,
 * bilinear, centred on (cx, cy). Drawing the mark itself costs a distance
 * field per pixel; scaling one drawn copy keeps the morph at the panel rate. */
static void add_scaled(fb_t *d, const fb_t *s, int cx, int cy, float sc) {
  int dw = (int)(s->w * sc), dh = (int)(s->h * sc), x0 = cx - dw / 2, y0 = cy - dh / 2;
  if (dw < 2 || dh < 2) return;
  int step = (int)(65536.0f / sc);
  for (int y = 0; y < dh; y++) {
    int yy = y0 + y;
    if (yy < 0 || yy >= d->h) continue;
    int sy = (int)(((y + 0.5f) / sc - 0.5f) * 65536.0f);
    if (sy < 0) sy = 0;
    int iy = sy >> 16, fy = (sy >> 8) & 255;
    if (iy >= s->h - 1) { iy = s->h - 2; fy = 255; }
    const uint32_t *r0 = s->back + (size_t)iy * s->w, *r1 = r0 + s->w;
    uint32_t *o = d->back + (size_t)yy * d->w;
    int sx = (int)((0.5f / sc - 0.5f) * 65536.0f);
    for (int x = 0; x < dw; x++, sx += step) {
      int xx = x0 + x, ix = sx < 0 ? 0 : sx >> 16, fx = sx < 0 ? 0 : (sx >> 8) & 255;
      if (xx < 0 || xx >= d->w) continue;
      if (ix >= s->w - 1) { ix = s->w - 2; fx = 255; }
      uint32_t c = mix(mix(r0[ix], r0[ix + 1], fx), mix(r1[ix], r1[ix + 1], fx), fy);
      if (!(c & 0xffffff)) continue;
      uint32_t p = o[xx];
      int r = (p & 255) + (c & 255), g = (p >> 8 & 255) + (c >> 8 & 255), b = (p >> 16 & 255) + (c >> 16 & 255);
      o[xx] = 0xff000000u | (r > 255 ? 255 : r) | (g > 255 ? 255 : g) << 8 | (b > 255 ? 255 : b) << 16;
    }
  }
}

void sysui_boot_draw(void) {
  /* the timeline advances by frames shown, at most one panel period each: the
   * first frames come while boot.sh is busy, and a time-based clock skipped
   * most of the morph; now a slow frame slows the motion instead */
  static float t = -1;
  static uint64_t t0;
  if (t < 0) t0 = U.t;
  t = t < 0 ? 0 : t + (U.dt > 17 ? 16.667f : (float)U.dt) / 1000.0f;
  /* It never stands in the way: a touch or a key goes straight to the lock screen
   * (a short fade), and slow frames cannot stretch it past ~4 s of real time.
   * The touch that skips is not passed on. */
  if ((U.pressed || U.key != K_NONE) && t < 3.15f) t = 3.15f;
  else if (U.t - t0 > 3600 && t < 2.9f) t = 2.9f;
  U.pressed = U.released = 0;
  U.key = K_NONE;
  const int W = U.fb.w, H = U.fb.h, CX = W / 2;
  static fb_t sp, bg, mk; /* the splash's backdrop, the check screen's, the mark on black */
  if (!bg.back) { /* all heavy pixels once, in the first frame (the splash's picture is still up) */
    surf_init(&sp, W, H);
    logo_backdrop(&sp);
    surf_init(&bg, W, H);
    rect(&bg, 0, 0, W, H, rgb(5, 6, 10));
    for (int r = 150; r > 0; r -= 10) circle(&bg, CX, 210, r, rgb(40, 110, 220), 8);
    int ms = (86 + 44) * 2; /* the splash's mark, same size and glow it settles at */
    surf_init(&mk, ms, ms);
    for (int i = 0; i < ms * ms; i++) mk.back[i] = 0xff000000u;
    logo_draw(&mk, ms / 2, ms / 2, 86, 1, 0.8f);
  }
  /* 0.15-0.95 s: the morph */
  float m = ease_out((t - 0.15f) / 0.8f);
  int k = (int)(m * 255);
  if (k >= 255) memcpy(U.fb.back, bg.back, (size_t)W * H * 4);
  else if (k <= 0) memcpy(U.fb.back, sp.back, (size_t)W * H * 4);
  else for (int i = 0; i < W * H; i++) U.fb.back[i] = mix(sp.back[i], bg.back[i], k);
  /* one drawn mark, scaled: no switch to another rendering, so nothing pops */
  add_scaled(&U.fb, &mk, CX, (int)lerpf(320, 210, m), lerpf(1, 62.0f / 86, m));
  if (m < 1) { /* the splash's underline and motto leave as the name moves */
    int ny = (int)lerpf(470, 300, m), uw = (int)(text_width(F_LIGHT, 46, "AL-AM-AMINE") * (1 - m));
    float ua = 1 - m * 2.2f; /* gone before the subtitle takes its place */
    if (uw > 2 && ua > 0) hgrad3(&U.fb, CX - uw / 2, ny + (int)lerpf(66, 48, m), uw, 2, C_ACC, C_PURP, C_BLUE, (int)(ua * 255));
    text_center(&U.fb, F_MONO, 14, ny + 84, "personal system  \xc2\xb7  secure  \xc2\xb7  yours", rgb(138, 132, 160), (int)((1 - m) * 255));
  }
  text_center(&U.fb, F_LIGHT, lerpf(46, 34, m), (int)lerpf(470, 300, m), "AL-AM-AMINE", mix(rgb(250, 248, 255), C_TEXT, (int)(m * 255)), 255);
  /* the subtitle rides under the name and arrives once the name has settled */
  float sa = ease_out((m - 0.7f) / 0.3f);
  text_center(&U.fb, F_UI, 17, (int)lerpf(470, 300, m) + 46, "system check", C_MUTED, (int)(sa * 255));
  for (int i = 0; i < 6; i++) {
    float li = t - 0.85f - i * 0.18f;
    if (li <= 0) continue;
    float la = ease_out(li / 0.3f);
    int y = 400 + i * 50 + (int)((1 - la) * 14);
    rrect(&U.fb, 40, y, W - 80, 42, 12, rgb(19, 23, 31), (int)(la * 255));
    uint32_t c = boot_ok[i] ? C_GOOD : C_WARN;
    icon_draw(&U.fb, boot_ok[i] ? IC_CHECK : IC_INFO, 64, y + 21, 18, c, (int)(la * 255));
    float fs = 18; /* Arabic lines run longer: shrink to fit the card rather than spill out */
    while (fs > 13 && text_width(F_UI, fs, boot_line[i]) > W - 80 - 64) fs -= 1;
    text(&U.fb, F_UI, fs, 88, y + 11 + (int)((18 - fs) / 2), boot_line[i], C_TEXT, (int)(la * 255));
  }
  float out = t - 2.9f; /* fade into the lock screen */
  if (out > 0) rect_a(&U.fb, 0, 0, W, H, rgb(0, 0, 0), out > 0.4f ? 255 : (int)(out / 0.4f * 255));
  if (t > 3.3f) {
    boot_state = 0;
    surf_free(&sp); /* 1.5 MB each, never needed again this boot */
    surf_free(&bg);
    surf_free(&mk);
  }
  U.animating = 1;
}

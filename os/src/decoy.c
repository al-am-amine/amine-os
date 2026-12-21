/* The decoy: what an intruder sees after the trap springs. It looks like an
 * ordinary phone that "just needs Wi-Fi to restore your apps", so the person
 * connects it to the internet, which lets Guard deliver the alert. Nothing in
 * here reaches the real system: every app opens the Wi-Fi sheet, and turning
 * the screen off drops back to the real lock screen. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "apps.h"
#include "i18n.h"
#include "guard.h"
#include "icons.h"

static int active, sheet, sel = -1, online_logged;
static char key[64];
static fb_t wall;
static uint64_t t0, joined_at;

int decoy_active(void) { return active; }

void decoy_start(void) {
  active = 1;
  sheet = 0;
  sel = -1;
  online_logged = 0;
  joined_at = 0;
  key[0] = 0;
  t0 = U.t;
  net_go_online();
  net_rescan();
}

void decoy_stop(void) {
  active = 0;
  sheet = 0;
  U.focus = 0;
  memset(key, 0, sizeof key);
}

static void paint_wall(void) {
  surf_init(&wall, U.fb.w, U.fb.h);
  /* calm teal-to-indigo wallpaper: deliberately not the AL-AM-AMINE look */
  for (int y = 0; y < wall.h; y++) {
    float t = (float)y / wall.h;
    for (int x = 0; x < wall.w; x++) {
      float s = (float)x / wall.w;
      float r = 18 + 30 * (1 - t) * s, g = 70 + 60 * (1 - t) - 30 * s * t, b = 110 + 70 * t;
      float d = (((x ^ y) & 3) - 1.5f) * 0.5f;
      wall.back[(size_t)y * wall.w + x] = rgb((int)(r + d), (int)(g + d), (int)(b + d));
    }
  }
}

static struct { const char *name; int r, g, b, icon; } FAKE[] = {
    {"Phone", 70, 190, 110, IC_PHONE},    {"Messages", 60, 150, 240, IC_CHAT}, {"Browser", 40, 120, 220, IC_WIFI},
    {"Photos", 240, 130, 70, IC_CAMERA},  {"Mail", 220, 80, 70, IC_MAIL},      {"Music", 230, 70, 120, IC_MUSIC},
    {"Store", 230, 170, 40, IC_BAG},      {"Settings", 130, 136, 150, IC_GEAR}};

static void sheet_draw(void) {
  int top = 170;
  rect_a(&U.fb, 0, 40, U.fb.w, U.fb.h - 40, rgb(0, 0, 0), 120);
  rrect(&U.fb, 0, top, U.fb.w, U.fb.h - top + 20, 22, rgb(246, 246, 250), 255);
  rrect(&U.fb, U.fb.w / 2 - 22, top + 10, 44, 5, 2, rgb(200, 200, 208), 255);
  text(&U.fb, F_UI, 26, 22, top + 28, "Connect to Wi-Fi", rgb(20, 22, 30), 255);
  const char *st = net_state();
  int connected = !strcmp(st, "COMPLETED") && net_link() == 1;
  if (connected && !online_logged) {
    online_logged = 1;
    guard_event("decoy is online");
  }
  const char *sub = connected ? "Connected. Restoring your apps and data..."
                    : joined_at ? "Connecting..."
                                : "Your phone needs the internet to restore your apps and data.";
  ui_wrap(22, top + 64, U.fb.w - 44, sub, 15, rgb(90, 94, 110), F_UI);
  int y = top + 110;
  if (connected) {
    /* endless "restoring" progress keeps the device online */
    float p = fmodf((U.t - t0) / 2600.0f, 1.0f);
    rrect(&U.fb, 22, y, U.fb.w - 44, 8, 4, rgb(222, 224, 232), 255);
    rrect(&U.fb, 22, y, (int)((U.fb.w - 44) * (0.15f + 0.8f * p)), 8, 4, rgb(60, 120, 230), 255);
    ui_wake(60);
    return;
  }
  wifi_net_t v[16];
  int n = net_networks(v, 16);
  if (!n) {
    text(&U.fb, F_UI, 19, 22, y + 8, "Looking for networks...", rgb(120, 124, 140), 255);
    static uint64_t last;
    if (U.t - last > 5000) { last = U.t; net_rescan(); }
    ui_wake(500);
    return;
  }
  for (int i = 0; i < n && y < U.fb.h - 70; i++) {
    if (!v[i].ssid[0]) continue;
    rect_t r = {12, y, U.fb.w - 24, 56};
    unsigned id = ui_id("dn", i);
    int clicked = 0;
    if (U.pressed && ui_hit(r) && !U.active) U.active = id;
    if (U.released && U.active == id) { clicked = ui_hit(r) && !U.moved; U.active = 0; }
    if (U.active == id && U.down) rrect(&U.fb, r.x, r.y, r.w, r.h, 12, rgb(228, 230, 238), 255);
    icon_draw(&U.fb, IC_WIFI, r.x + 26, r.y + 28, 22, rgb(60, 64, 80), 255);
    text(&U.fb, F_UI, 21, r.x + 52, r.y + 16, v[i].ssid, rgb(20, 22, 30), 255);
    if (v[i].secure) icon_draw(&U.fb, IC_LOCK, r.x + r.w - 24, r.y + 28, 16, rgb(120, 124, 140), 255);
    if (clicked) {
      if (v[i].secure) { sel = i; key[0] = 0; }
      else { net_join(v[i].ssid, ""); joined_at = U.t; sel = -1; }
    }
    y += 58;
    if (sel == i) {
      if (ui_field(ui_id("dkey", 0), (rect_t){12, y, U.fb.w - 24 - 118, 50}, key, sizeof key, "Password", 1) || U.kb_enter) {}
      if (ui_button(ui_id("djoin", 0), (rect_t){U.fb.w - 12 - 110, y, 110, 50}, "Connect", B_ACCENT) || U.kb_enter) {
        if (strlen(key) >= 8) { net_join(v[i].ssid, key); joined_at = U.t; sel = -1; U.focus = 0; }
        else ui_toast("Password is too short");
      }
      y += 60;
    }
  }
  ui_wake(1000);
}

void decoy_draw(void) {
  if (!wall.back) paint_wall();
  if (U.key == K_BACK) { if (U.focus) U.focus = 0; else sheet = 0; }
  if (U.key == K_HOME) { sheet = 0; U.focus = 0; }
  blit(&U.fb, &wall, 0, 40, 0, 40, U.fb.w, U.fb.h - 40);
  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  char t[16], d[48];
  strftime(t, sizeof t, "%H:%M", &tm);
  fmt_date(d, sizeof d, &tm);
  text_center(&U.fb, F_LIGHT, 72, 70, t, rgb(255, 255, 255), 255);
  text_center(&U.fb, F_UI, 20, 158, d, rgb(225, 235, 245), 255);
  /* setup card */
  rect_t c = {16, 206, U.fb.w - 32, 112};
  rrect(&U.fb, c.x, c.y, c.w, c.h, 18, rgb(255, 255, 255), 230);
  text(&U.fb, F_UI, 22, c.x + 18, c.y + 16, "Finish setting up", rgb(20, 22, 30), 255);
  text(&U.fb, F_UI, 17, c.x + 18, c.y + 44, "Connect to Wi-Fi to restore your apps", rgb(90, 94, 110), 255);
  if (!sheet && ui_button(ui_id("dset", 0), (rect_t){c.x + c.w - 128, c.y + 64, 112, 38}, "Connect", B_ACCENT)) sheet = 1;
  /* app grid: 4 x 2 */
  int gw = (U.fb.w - 32) / 4;
  for (int i = 0; i < 8; i++) {
    int cx = 16 + (i % 4) * gw + gw / 2, cy = 400 + (i / 4) * 120;
    rect_t r = {cx - gw / 2, cy - 36, gw, 100};
    unsigned id = ui_id("dapp", i);
    float p = 0;
    if (!sheet && ui_tile_logic(id, r, &p)) sheet = 1;
    int s = 60 - (int)(p * 6);
    uint32_t c = rgb(FAKE[i].r, FAKE[i].g, FAKE[i].b);
    rrect_vg(&U.fb, cx - s / 2, cy - s / 2, s, s, 16, mix(c, rgb(255, 255, 255), 40), mix(c, rgb(0, 0, 0), 40), 255);
    rrect(&U.fb, cx - s / 2, cy - s / 2, s, s / 2, 16, rgb(255, 255, 255), 30);
    if (FAKE[i].icon) icon_draw(&U.fb, FAKE[i].icon, cx, cy, 30, rgb(255, 255, 255), 250);
    else {
      char ini[2] = {FAKE[i].name[0], 0};
      int w = text_width(F_UI, 28, ini);
      text(&U.fb, F_UI, 28, cx - w / 2, cy - 16, ini, rgb(255, 255, 255), 250);
    }
    int w = text_width(F_UI, 17, FAKE[i].name);
    text(&U.fb, F_UI, 17, cx - w / 2, cy + 38, FAKE[i].name, rgb(255, 255, 255), 255);
  }
  /* dock hint */
  rrect(&U.fb, U.fb.w / 2 - 60, U.fb.h - 14, 120, 5, 2, rgb(255, 255, 255), 140);
  if (sheet) sheet_draw();
}

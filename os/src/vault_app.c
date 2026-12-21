/* Vault app: setup, unlock, list/search, detail (type to PC over Bluetooth), edit. */
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <math.h>

#include "../third_party/monocypher/monocypher.h"
#include "apps.h"
#include "i18n.h"
#include "hid.h"
#include "icons.h"
#include "vault.h"

#define VAULT_PATH "/data/alm/vault.alm"
#define IDLE_LOCK_MS (3 * 60 * 1000)

enum { S_SETUP, S_LOCKED, S_LIST, S_DETAIL, S_EDIT };
static int st, sel = -1, reveal, confirm_del, busy;
static char pw1[128], pw2[128], query[64], msg[96];
static ventry_t ed;   /* edit buffer */
static int ed_new;
static uint64_t last_use;

static void wipe_inputs(void) {
  crypto_wipe(pw1, sizeof pw1);
  crypto_wipe(pw2, sizeof pw2);
  crypto_wipe(&ed, sizeof ed);
}

void vault_app_lock(void) {
  if (V.unlocked) vault_lock();
  wipe_inputs();
  sel = -1;
  reveal = confirm_del = 0;
  query[0] = 0;
  if (st != S_SETUP) st = S_LOCKED;
}

static void v_enter(void) {
  vault_init(VAULT_PATH);
  st = vault_exists() ? (V.unlocked ? S_LIST : S_LOCKED) : S_SETUP;
  msg[0] = 0;
  last_use = U.t;
}

static void v_leave(void) { vault_app_lock(); }

static int v_back(void) {
  U.focus = 0;
  if (st == S_EDIT) { crypto_wipe(&ed, sizeof ed); st = ed_new ? S_LIST : S_DETAIL; return 1; }
  if (st == S_DETAIL) { st = S_LIST; sel = -1; reveal = confirm_del = 0; return 1; }
  return 0; /* leave the app (which locks it) */
}

/* header with our own back handling */
static void hdr(const char *title) {
  rect(&U.fb, 0, 40, U.fb.w, 56, C_BG);
  if (ui_button(ui_id("v-back", st), (rect_t){6, 46, 54, 44}, "‹", B_GHOST))
    if (!v_back()) app_pop();
  text(&U.fb, F_UI, 27, 66, 54, title, C_TEXT, 255);
  rect(&U.fb, 0, 95, U.fb.w, 1, C_LINE);
}

static void type_out(const char *s, const char *what) {
  char r[96];
  if (hid_type(s, r, sizeof r) == 0) {
    snprintf(msg, sizeof msg, tr("%s typed"), what);
    if (sel >= 0) { V.e[sel].uses++; vault_save(); }
  } else if (!strcmp(r, "ERR no-daemon")) snprintf(msg, sizeof msg, "Bluetooth keyboard service is off");
  else if (!strncmp(r, "ERR not-connected", 17)) snprintf(msg, sizeof msg, "No PC connected - pair in Keyboard");
  else snprintf(msg, sizeof msg, tr("Typing failed: %s"), r);
  ui_toast(msg);
}

/* ----------------------------------------------------------------- setup */

static void draw_setup(void) {
  hdr("New vault");
  int y = 112;
  ui_wrap(20, y, U.fb.w - 40, "Choose a master password. It encrypts everything (Argon2 + XChaCha20) and cannot be recovered.", 20, C_MUTED, F_UI);
  y += 76;
  ui_field(ui_id("v-pw1", 0), (rect_t){16, y, U.fb.w - 32, 54}, pw1, sizeof pw1, "Master password", 1);
  y += 66;
  int go = ui_field(ui_id("v-pw2", 0), (rect_t){16, y, U.fb.w - 32, 54}, pw2, sizeof pw2, "Repeat it", 1);
  y += 70;
  if (ui_button(ui_id("v-create", 0), (rect_t){16, y, U.fb.w - 32, 52}, busy ? "Creating…" : "Create vault", B_ACCENT) || go) {
    if (strlen(pw1) < 8) ui_toast("Use at least 8 characters");
    else if (strcmp(pw1, pw2)) ui_toast("Passwords differ");
    else busy = 1;
  }
  if (busy == 1) { busy = 2; U.animating = 1; return; } /* show "Creating…" first */
  if (busy == 2) {
    busy = 0;
    if (vault_create(pw1) == 0) { st = S_LIST; U.focus = 0; ui_toast("Vault ready"); }
    else ui_toast("Could not write the vault");
    wipe_inputs();
  }
}

/* ---------------------------------------------------------------- locked */

static void draw_locked(void) {
  hdr("Vault");
  int y = 140;
  /* lock glyph */
  int cx = U.fb.w / 2;
  circle(&U.fb, cx, y + 8, 26, C_ACC2, 255);
  circle(&U.fb, cx, y + 8, 19, C_BG, 255);
  rect(&U.fb, cx - 30, y + 10, 60, 44, C_BG);
  rrect(&U.fb, cx - 32, y + 10, 64, 46, 8, C_ACC, 255);
  circle(&U.fb, cx, y + 30, 6, C_BG, 255);
  y += 86;
  text_center(&U.fb, F_UI, 21, y, "Locked", C_MUTED, 255);
  y += 44;
  int wait = vault_fail_delay();
  int go = ui_field(ui_id("v-master", 0), (rect_t){16, y, U.fb.w - 32, 54}, pw1, sizeof pw1, "Master password", 1);
  y += 70;
  char lbl[48];
  if (wait > 0) { snprintf(lbl, sizeof lbl, tr("Wait %ds"), wait); ui_wake(1000); }
  else snprintf(lbl, sizeof lbl, busy ? "Unlocking…" : "Unlock");
  if ((ui_button(ui_id("v-unlock", 0), (rect_t){16, y, U.fb.w - 32, 52}, lbl, B_ACCENT) || go) && !wait && pw1[0]) busy = 1;
  if (busy == 1) { busy = 2; U.animating = 1; return; }
  if (busy == 2) {
    busy = 0;
    int r = vault_unlock(pw1);
    wipe_inputs();
    if (r == 0) { st = S_LIST; U.focus = 0; last_use = U.t; }
    else if (r == -1) ui_toast("Wrong password");
    else if (r == -3) ui_toast("Too many attempts");
    else ui_toast("Vault file unreadable");
  }
}

/* ----------------------------------------------------------- look & feel */

static const int kind_icon[V_NKIND] = {IC_LOCK, IC_MAIL, IC_SHIELD, IC_NOTE, IC_BAG};
static const char *kind_label[V_NKIND] = {"Login", "Email", "Key", "Note", "Card"};
static uint32_t kind_tint(int k) {
  const uint32_t t[V_NKIND] = {C_ACC, C_BLUE, C_WARN, C_GOOD, C_PURP};
  return k >= 0 && k < V_NKIND ? t[k] : C_MUTED;
}

/* rounded gradient badge with the first letter (or the kind icon) */
static void avatar(int x, int y, int sz, const ventry_t *e) {
  uint32_t t = kind_tint(e->kind);
  rrect(&U.fb, x, y, sz, sz, sz * 3 / 10, mix(t, rgb(0, 0, 0), 50), 255);
  unsigned char c = (unsigned char)e->title[0];
  if (c && c < 128) {
    char ini[2] = {(char)(c >= 'a' && c <= 'z' ? c - 32 : c), 0};
    int px = sz * 46 / 100, iw = text_width(F_UI, px, ini);
    text(&U.fb, F_UI, px, x + sz / 2 - iw / 2, y + sz / 2 - px * 6 / 10, ini, rgb(255, 255, 255), 255);
  } else icon_draw(&U.fb, kind_icon[e->kind], x + sz / 2, y + sz / 2, sz / 2, rgb(255, 255, 255), 255);
}

/* rough strength: length x alphabet; 0 weak .. 3 strong */
static int strength(const char *p, int *bits) {
  int lo = 0, up = 0, dg = 0, sy = 0, n = 0;
  for (const unsigned char *q = (const unsigned char *)p; *q; q++, n++) {
    if (*q >= 'a' && *q <= 'z') lo = 1;
    else if (*q >= 'A' && *q <= 'Z') up = 1;
    else if (*q >= '0' && *q <= '9') dg = 1;
    else sy = 1;
  }
  int set = lo * 26 + up * 26 + dg * 10 + sy * 32;
  float b = set ? n * log2f((float)set) : 0;
  *bits = (int)b;
  return b < 40 ? 0 : b < 64 ? 1 : b < 90 ? 2 : 3;
}

static void strength_bar(int x, int y, int w, const char *p) {
  if (!p[0]) return;
  int bits, s = strength(p, &bits);
  static const char *nm[] = {"Weak", "Fair", "Good", "Strong"};
  uint32_t c = s == 0 ? C_BAD : s == 1 ? C_WARN : s == 2 ? C_ACC : C_GOOD;
  int sw = (w - 3 * 6 - 120) / 4;
  for (int i = 0; i < 4; i++) rrect(&U.fb, x + i * (sw + 6), y + 5, sw, 6, 3, i <= s ? c : C_LINE, 255);
  char l[96];
  snprintf(l, sizeof l, tr("%s · %d bits"), nm[s], bits);
  text(&U.fb, F_UI, 16, x + 4 * (sw + 6) + 4, y, l, c, 255);
}

/* ------------------------------------------------------------------ list */

static int kfilter = -1; /* -1 = all kinds */

static int matches(const ventry_t *e) {
  if (kfilter >= 0 && e->kind != kfilter) return 0;
  if (!query[0]) return 1;
  return strcasestr(e->title, query) || strcasestr(e->user, query) || strcasestr(e->url, query);
}

static void start_new(int kind) {
  memset(&ed, 0, sizeof ed);
  ed.kind = kind;
  if (kind != V_NOTE) vault_genpass(ed.pass, 20, 1);
  ed_new = 1;
  reveal = 0;
  st = S_EDIT;
}

static void draw_list(void) {
  hdr("Vault");
  if (ui_button(ui_id("v-lock", 0), (rect_t){U.fb.w - 132, 48, 60, 40}, "Lock", B_GHOST)) { vault_app_lock(); return; }
  if (ui_button(ui_id("v-add", 0), (rect_t){U.fb.w - 66, 48, 54, 40}, "+", B_ACCENT)) { start_new(kfilter >= 0 ? kfilter : V_LOGIN); return; }
  char ph[40];
  snprintf(ph, sizeof ph, V.n == 1 ? "Search 1 item" : "Search %d items", V.n);
  ui_field(ui_id("v-q", 0), (rect_t){12, 104, U.fb.w - 24, 48}, query, sizeof query, ph, 0);
  /* kind filter chips */
  {
    static const char *fl[] = {"All", "Logins", "Email", "Keys", "Notes", "Cards"};
    int x = 12, y = 160;
    for (int i = 0; i < 6; i++) {
      int w = text_width(F_UI, 17, fl[i]) + 26, on = kfilter == i - 1;
      unsigned id = ui_id("v-kf", i);
      float pr;
      if (ui_tile_logic(id, (rect_t){x, y, w, 34}, &pr)) kfilter = i - 1;
      rrect(&U.fb, x, y, w, 34, 17, on ? (i ? kind_tint(i - 1) : C_ACC) : C_CARD2, on ? 230 : 255);
      text(&U.fb, F_UI, 17, x + 13, y + 8, fl[i], on ? rgb(20, 14, 10) : C_TEXT, 255);
      x += w + 6;
    }
  }
  rect_t view = {0, 202, U.fb.w, U.fb.h - 202 - ui_kb_height()};
  int idx[V_MAX], n = 0;
  for (int i = 0; i < V.n; i++) if (matches(&V.e[i])) idx[n++] = i;
  clip(&U.fb, view.x, view.y, view.w, view.h);
  int rh = 76;
  int off = ui_scroll(ui_id("v-list", 0), view, n * rh + 12);
  if (!n) {
    int cy = view.y + 90;
    circle(&U.fb, U.fb.w / 2, cy, 44, C_CARD2, 255);
    icon_draw(&U.fb, IC_LOCK, U.fb.w / 2, cy, 36, C_ACC, 255);
    text_center(&U.fb, F_UI, 22, cy + 66, V.n ? "Nothing matches" : "Your vault is empty", C_TEXT, 255);
    text_center(&U.fb, F_UI, 18, cy + 96, V.n ? "Try another word or filter" : "Tap + to add a login, key or note", C_MUTED, 255);
  }
  for (int k = 0; k < n; k++) {
    ventry_t *e = &V.e[idx[k]];
    rect_t r = {12, view.y + 4 + k * rh - off, U.fb.w - 24, rh - 8};
    if (r.y + r.h < view.y || r.y > view.y + view.h) continue;
    float pr;
    unsigned id = ui_id("v-row", idx[k]);
    if (ui_tile_logic(id, r, &pr)) { sel = idx[k]; st = S_DETAIL; reveal = confirm_del = 0; U.focus = 0; }
    rrect(&U.fb, r.x, r.y, r.w, r.h, 16, mix(C_CARD, C_CARD2, (int)(pr * 255)), 255);
    avatar(r.x + 12, r.y + 10, 48, e);
    text(&U.fb, F_UI, 22, r.x + 74, r.y + 11, e->title[0] ? e->title : "(untitled)", C_TEXT, 255);
    text(&U.fb, F_UI, 17, r.x + 74, r.y + 38, e->user[0] ? e->user : kind_label[e->kind], C_MUTED, 255);
    icon_draw(&U.fb, kind_icon[e->kind], r.x + r.w - 26, r.y + r.h / 2, 18, kind_tint(e->kind), 200);
  }
}

/* ---------------------------------------------------------------- detail */

/* one field in the detail card; returns 1 when its "Type" chip was tapped */
static int drow(int *y, int i, const char *k, const char *v, int mono, int can_type) {
  if (!v[0]) return 0;
  int x = 28, w = U.fb.w - 56 - (can_type ? 78 : 0);
  text(&U.fb, F_UI, 15, x, *y, k, C_MUTED, 255);
  int h = ui_wrap(x, *y + 18, w, v, 17, C_TEXT, mono ? F_MONO : F_UI);
  int hit = 0;
  if (can_type) hit = ui_button(ui_id("v-ty", i), (rect_t){U.fb.w - 28 - 70, *y + 4, 70, 36}, "Type", B_GHOST);
  *y += 18 + (h > 24 ? h : 24) + 16;
  return hit;
}

static void draw_detail(void) {
  if (sel < 0 || sel >= V.n) { st = S_LIST; return; }
  ventry_t *e = &V.e[sel];
  hdr(kind_label[e->kind]);
  if (ui_button(ui_id("v-edit", 0), (rect_t){U.fb.w - 80, 48, 68, 40}, "Edit", B_GHOST)) {
    ed = *e;
    ed_new = 0;
    reveal = 0;
    st = S_EDIT;
    return;
  }
  rect_t view = {0, 96, U.fb.w, U.fb.h - 96};
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 600;
  int off = ui_scroll(ui_id("v-det", sel), view, content_h);
  int y = 112 - off, y0 = y;
  /* hero */
  avatar(16, y, 72, e);
  text(&U.fb, F_UI, 27, 104, y + 8, e->title[0] ? e->title : "Entry", C_TEXT, 255);
  char sub[64];
  if (e->updated) {
    struct tm tm;
    time_t t = (time_t)e->updated;
    localtime_r(&t, &tm);
    { char dd[40]; fmt_day_month(dd, sizeof dd, &tm, 1); snprintf(sub, sizeof sub, tr("Updated %s"), dd); }
  } else snprintf(sub, sizeof sub, "%s", kind_label[e->kind]);
  text(&U.fb, F_UI, 17, 104, y + 44, sub, C_MUTED, 255);
  y += 92;
  /* fields card */
  int cy = y;
  static int card_h = 100;
  ui_card((rect_t){16, cy, U.fb.w - 32, card_h});
  y += 16;
  static const char *ul[V_NKIND] = {"USERNAME", "EMAIL", "KEY NAME", "", "CARDHOLDER"};
  static const char *pl[V_NKIND] = {"PASSWORD", "PASSWORD", "SECRET KEY", "", "NUMBER / PIN"};
  if (drow(&y, 0, ul[e->kind][0] ? ul[e->kind] : "USERNAME", e->user, 0, 1)) type_out(e->user, "Username");
  if (e->pass[0]) {
    int n = strlen(e->pass);
    if (n > 16) n = 16;
    char d2[16 * 3 + 1];
    for (int i = 0; i < n; i++) memcpy(d2 + i * 3, "\xe2\x80\xa2", 3); /* U+2022 bullet */
    d2[n * 3] = 0;
    int py = y;
    if (drow(&y, 1, pl[e->kind][0] ? pl[e->kind] : "PASSWORD", reveal ? e->pass : d2, 1, 1)) type_out(e->pass, "Password");
    if (ui_button(ui_id("v-rv", 0), (rect_t){U.fb.w - 28 - 70 - 64, py + 4, 58, 36}, reveal ? "Hide" : "Show", B_GHOST)) reveal = !reveal;
    if (e->kind != V_CARD) { strength_bar(28, y - 8, U.fb.w - 56, e->pass); y += 18; }
  }
  if (drow(&y, 2, e->kind == V_EMAIL ? "SERVER" : "WEBSITE", e->url, 0, 1)) type_out(e->url, "Address");
  if (drow(&y, 3, "NOTES", e->notes, 0, 1)) type_out(e->notes, "Notes");
  card_h = y - cy;
  y += 16;
  int w = U.fb.w - 32, h = 52, g = 10;
  if (e->user[0] && e->pass[0]) {
    if (ui_button(ui_id("v-tl", 0), (rect_t){16, y, w, h}, "Log in on PC: user, Tab, password, Enter", B_ACCENT)) {
      char both[V_USER + V_PASS + 4];
      snprintf(both, sizeof both, "%s\t%s\n", e->user, e->pass);
      type_out(both, "Login");
      crypto_wipe(both, sizeof both);
    }
    y += h + g;
  }
  if (ui_button(ui_id("v-del", confirm_del), (rect_t){16, y, w, h}, confirm_del ? "Tap again to delete for good" : "Delete", B_DANGER)) {
    if (!confirm_del) confirm_del = 1;
    else {
      vault_delete(sel);
      vault_save();
      sel = -1;
      st = S_LIST;
      ui_toast("Deleted");
      return;
    }
  }
  y += h + 24;
  content_h = y - y0 + 24;
}

/* ------------------------------------------------------------------ edit */

static int gen_len = 20, gen_sym = 1;

/* labelled input; returns the field's height used */
static int efield(int *y, int i, const char *label, char *buf, int cap, const char *hint, int secret, int w) {
  text(&U.fb, F_UI, 15, 20, *y, label, C_MUTED, 255);
  ui_field(ui_id("v-f", i), (rect_t){16, *y + 18, w, 52}, buf, cap, hint, secret);
  *y += 18 + 52 + 14;
  return 0;
}

static void draw_edit(void) {
  hdr(ed_new ? "New item" : "Edit");
  int save = ui_button(ui_id("v-save", 0), (rect_t){U.fb.w - 86, 48, 74, 40}, "Save", B_ACCENT);
  rect_t view = {0, 96, U.fb.w, U.fb.h - 96 - ui_kb_height()};
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 900;
  int off = ui_scroll(ui_id("v-ed", 0), view, content_h);
  int y = 108 - off, y0 = y, w = U.fb.w - 32;
  /* kind: five icon tiles */
  {
    int cw = (w - 4 * 8) / V_NKIND;
    for (int k = 0; k < V_NKIND; k++) {
      rect_t r = {16 + k * (cw + 8), y, cw, 70};
      float pr;
      if (ui_tile_logic(ui_id("v-kind", k), r, &pr)) ed.kind = k;
      int on = ed.kind == k;
      uint32_t t = kind_tint(k);
      rrect(&U.fb, r.x, r.y, r.w, r.h, 14, on ? mix(C_CARD2, t, 70) : C_CARD, 255);
      if (on) rrect(&U.fb, r.x, r.y + r.h - 4, r.w, 4, 2, t, 255);
      icon_draw(&U.fb, kind_icon[k], r.x + r.w / 2, r.y + 26, 22, on ? t : C_MUTED, 255);
      int lw = text_width(F_UI, 15, kind_label[k]);
      text(&U.fb, F_UI, 15, r.x + r.w / 2 - lw / 2, r.y + 46, kind_label[k], on ? C_TEXT : C_MUTED, 255);
    }
    y += 86;
  }
  int k = ed.kind;
  efield(&y, 0, "TITLE", ed.title, V_TITLE, k == V_LOGIN ? "e.g. GitHub" : k == V_EMAIL ? "e.g. Work mail" : k == V_KEY ? "e.g. Server SSH" : k == V_NOTE ? "e.g. Recovery codes" : "e.g. Bank card", 0, w);
  /* quick titles for logins */
  if (k == V_LOGIN && !ed.title[0]) {
    static const char *qt[] = {"Google", "Facebook", "Instagram", "GitHub", "Microsoft", "Apple", "X", "TikTok"};
    static const char *qu[] = {"accounts.google.com", "facebook.com", "instagram.com", "github.com", "login.live.com", "appleid.apple.com", "x.com", "tiktok.com"};
    int x = 16, row = 0;
    for (int i = 0; i < 8; i++) {
      int cw2 = text_width(F_UI, 17, qt[i]) + 24;
      if (x + cw2 > U.fb.w - 16) { x = 16; row++; }
      rect_t r = {x, y + row * 42, cw2, 34};
      float pr;
      if (ui_tile_logic(ui_id("v-qt", i), r, &pr)) {
        snprintf(ed.title, sizeof ed.title, "%s", qt[i]);
        if (!ed.url[0]) snprintf(ed.url, sizeof ed.url, "%s", qu[i]);
      }
      rrect(&U.fb, r.x, r.y, r.w, r.h, 17, mix(C_CARD2, C_ACC, (int)(pr * 120)), 255);
      text(&U.fb, F_UI, 17, r.x + 12, r.y + 8, qt[i], C_TEXT, 255);
      x += cw2 + 6;
    }
    y += (row + 1) * 42 + 6;
  }
  if (k != V_NOTE) {
    static const char *ul[V_NKIND] = {"USERNAME OR EMAIL", "EMAIL ADDRESS", "KEY NAME / ID", "", "NAME ON CARD"};
    efield(&y, 1, ul[k], ed.user, V_USER, k == V_EMAIL ? "you@example.com" : "", 0, w);
    static const char *pl[V_NKIND] = {"PASSWORD", "PASSWORD", "SECRET KEY", "", "NUMBER / PIN"};
    text(&U.fb, F_UI, 15, 20, y, pl[k], C_MUTED, 255);
    int fw = w - 70;
    ui_field(ui_id("v-f", 2), (rect_t){16, y + 18, fw, 52}, ed.pass, V_PASS, "", !reveal);
    if (ui_button(ui_id("v-eye", 0), (rect_t){16 + fw + 8, y + 18, 62, 52}, reveal ? "Hide" : "Show", B_GHOST)) reveal = !reveal;
    y += 18 + 52 + 10;
    if (k != V_CARD) {
      strength_bar(18, y, w - 4, ed.pass);
      y += 26;
      /* generator */
      int gy = y;
      ui_card((rect_t){16, gy, w, 128});
      text(&U.fb, F_UI, 18, 32, gy + 14, "Generate", C_TEXT, 255);
      static const char *ll[] = {"12", "16", "20", "32", "64"};
      static const int lv[] = {12, 16, 20, 32, 64};
      int li = 2;
      for (int i = 0; i < 5; i++) if (lv[i] == gen_len) li = i;
      int ni = ui_segmented(ui_id("v-glen", 0), (rect_t){28, gy + 42, w - 24, 40}, ll, 5, li);
      if (ni >= 0 && ni != li) gen_len = lv[ni];
      text(&U.fb, F_UI, 17, 32, gy + 96, "Symbols", C_MUTED, 255);
      ui_toggle(ui_id("v-gsym", 0), 110, gy + 88, &gen_sym);
      if (ui_button(ui_id("v-gen", 0), (rect_t){16 + w - 140, gy + 88, 128, 34}, "New password", B_ACCENT)) {
        vault_genpass(ed.pass, gen_len, gen_sym);
        reveal = 1;
      }
      y += 128 + 14;
    }
  }
  efield(&y, 3, k == V_EMAIL ? "SERVER (OPTIONAL)" : "WEBSITE (OPTIONAL)", ed.url, V_URL, k == V_EMAIL ? "imap.example.com" : "example.com", 0, w);
  efield(&y, 4, "NOTES", ed.notes, V_NOTES, k == V_NOTE ? "Write anything" : "Optional", 0, w);
  if (ui_button(ui_id("v-save2", 0), (rect_t){16, y + 4, w, 54}, ed_new ? "Add to vault" : "Save changes", B_ACCENT)) save = 1;
  y += 80;
  content_h = y - y0 + 20;
  if (save) {
    if (!ed.title[0]) { ui_toast("Give it a title"); return; }
    if (k == V_NOTE) ed.pass[0] = ed.user[0] = 0;
    ventry_t *e = ed_new ? vault_add() : &V.e[sel];
    if (!e) { ui_toast("Vault is full"); return; }
    uint32_t uses = ed_new ? 0 : e->uses;
    *e = ed;
    e->uses = uses;
    e->updated = time(0);
    if (vault_save()) ui_toast("Save failed");
    else ui_toast("Saved");
    crypto_wipe(&ed, sizeof ed);
    U.focus = 0;
    if (ed_new) { sel = V.n - 1; }
    st = S_DETAIL;
    reveal = 0;
  }
}

/* ------------------------------------------------------------------ main */

static void v_draw(void) {
  if (V.unlocked) {
    if (U.last_input > last_use) last_use = U.last_input;
    if (U.t - last_use > IDLE_LOCK_MS) { vault_app_lock(); ui_toast("Vault locked (idle)"); }
  }
  if (!V.unlocked && st > S_LOCKED) st = vault_exists() ? S_LOCKED : S_SETUP;
  switch (st) {
    case S_SETUP: draw_setup(); break;
    case S_LOCKED: draw_locked(); break;
    case S_LIST: draw_list(); break;
    case S_DETAIL: draw_detail(); break;
    case S_EDIT: draw_edit(); break;
  }
}

const app_t APP_VAULT = {"Vault", "keys · passwords · notes", 0, v_draw, v_enter, v_leave, v_back};

/* Symbols: every emoji, symbol and letter the phone can draw (unidb.c), by
 * category or by name ("heart", "euro", "arrow left"...). Tapping one opens a
 * card: type it on the paired PC over Bluetooth, or keep it in the keyboard's
 * recent symbols for typing on the phone. */
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "i18n.h"
#include "hid.h"
#include "unidb.h"

static int cat, pick = -1, picker;
static char query[48], last_q[48] = "\x01";
static int res[4800], nres;

static int utf8(uint32_t cp, char *o) {
  if (cp < 0x80) { o[0] = (char)cp; o[1] = 0; return 1; }
  if (cp < 0x800) { o[0] = (char)(0xC0 | cp >> 6); o[1] = (char)(0x80 | (cp & 63)); o[2] = 0; return 2; }
  if (cp < 0x10000) {
    o[0] = (char)(0xE0 | cp >> 12); o[1] = (char)(0x80 | (cp >> 6 & 63)); o[2] = (char)(0x80 | (cp & 63)); o[3] = 0;
    return 3;
  }
  o[0] = (char)(0xF0 | cp >> 18); o[1] = (char)(0x80 | (cp >> 12 & 63)); o[2] = (char)(0x80 | (cp >> 6 & 63));
  o[3] = (char)(0x80 | (cp & 63)); o[4] = 0;
  return 4;
}

/* all words of the query must appear in the name: "arrow left" finds "leftwards arrow" */
static int name_match(const char *name, const char *q) {
  char w[48];
  while (*q) {
    while (*q == ' ') q++;
    int n = 0;
    while (*q && *q != ' ' && n < 47) {
      char c = *q++;
      w[n++] = c >= 'A' && c <= 'Z' ? c + 32 : c;
    }
    w[n] = 0;
    if (n && !strstr(name, w)) return 0;
  }
  return 1;
}

static void refilter(void) {
  if (!strcmp(query, last_q)) return;
  snprintf(last_q, sizeof last_q, "%s", query);
  nres = 0;
  if (query[0]) {
    for (int i = 0; i < UDB_N && nres < (int)(sizeof res / sizeof res[0]); i++)
      if (name_match(UDB_NAMES + UDB_OFF[i], query)) res[nres++] = i;
  } else {
    const udb_cat_t *c = &UDB_CAT[cat];
    for (int i = 0; i < c->n; i++) res[nres++] = c->start + i;
  }
  pick = -1;
}

static void s_enter(void) {
  last_q[0] = 1;
  pick = -1;
  picker = 0;
}

static int s_back(void) {
  if (pick >= 0) { pick = -1; return 1; }
  if (picker) { picker = 0; return 1; }
  if (query[0]) { query[0] = 0; U.focus = 0; return 1; }
  return 0;
}

static void type_pc(const char *s) {
  char r[96];
  if (hid_type(s, r, sizeof r) == 0) ui_toast("Typed on the PC");
  else if (!strcmp(r, "ERR no-daemon")) ui_toast("Bluetooth keyboard service is off");
  else if (!strncmp(r, "ERR not-connected", 17)) ui_toast("No PC connected - pair in Keyboard");
  else ui_toast("Typing failed");
}

static void s_draw(void) {
  app_header("Symbols");
  int W = U.fb.w;
  char ph[48];
  snprintf(ph, sizeof ph, tr("Search %d symbols"), UDB_N);
  ui_field(ui_id("sy-q", 0), (rect_t){12, 104, W - 24, 48}, query, sizeof query, ph, 0);
  refilter();

  /* category bar: < Emoji 706 >  (tap the middle for every category) */
  int by = 160;
  if (!query[0]) {
    if (ui_button(ui_id("sy-prev", 0), (rect_t){12, by, 52, 44}, "\xe2\x80\xb9", B_GHOST)) { cat = (cat + UDB_NCAT - 1) % UDB_NCAT; last_q[0] = 1; }
    if (ui_button(ui_id("sy-next", 0), (rect_t){W - 64, by, 52, 44}, "\xe2\x80\xba", B_GHOST)) { cat = (cat + 1) % UDB_NCAT; last_q[0] = 1; }
    char lb[48];
    snprintf(lb, sizeof lb, "%s  \xc2\xb7  %d", UDB_CAT[cat].label, UDB_CAT[cat].n);
    if (ui_button(ui_id("sy-cat", 0), (rect_t){70, by, W - 140, 44}, lb, B_NORMAL)) picker = !picker;
  } else {
    char lb[48];
    snprintf(lb, sizeof lb, nres == 1 ? tr("1 match") : tr("%d matches"), nres);
    text_center(&U.fb, F_UI, 18, by + 12, lb, C_MUTED, 255);
  }
  refilter();

  rect_t view = {0, by + 52, W, U.fb.h - by - 52 - ui_kb_height()};
  clip(&U.fb, view.x, view.y, view.w, view.h);
  if (picker && !query[0]) { /* every category as a tile */
    int cols = 2, cw = (W - 36) / cols, ch = 56;
    int off = ui_scroll(ui_id("sy-pk", 0), view, (UDB_NCAT + 1) / 2 * (ch + 8) + 16);
    for (int i = 0; i < UDB_NCAT; i++) {
      rect_t r = {12 + i % cols * (cw + 12), view.y + 6 + i / cols * (ch + 8) - off, cw, ch};
      float pr;
      if (ui_tile_logic(ui_id("sy-ct", i), r, &pr)) { cat = i; picker = 0; last_q[0] = 1; }
      rrect(&U.fb, r.x, r.y, r.w, r.h, 14, i == cat ? mix(C_CARD2, C_ACC, 90) : mix(C_CARD, C_CARD2, (int)(pr * 255)), 255);
      char sample[8];
      utf8(UDB_CP[UDB_CAT[i].start + (UDB_CAT[i].n > 3 ? 3 : 0)], sample);
      text(&U.fb, F_UI, 27, r.x + 14, r.y + 12, sample, C_TEXT, 255);
      text(&U.fb, F_UI, 19, r.x + 54, r.y + 9, UDB_CAT[i].label, C_TEXT, 255);
      char n[16];
      snprintf(n, sizeof n, "%d", UDB_CAT[i].n);
      text(&U.fb, F_UI, 15, r.x + 54, r.y + 32, n, C_MUTED, 255);
    }
    clip_reset(&U.fb);
    return;
  }
  /* glyph grid */
  int cols = 6, cw = W / cols, ch = 68;
  int rows = (nres + cols - 1) / cols;
  int off = ui_scroll(ui_id("sy-grid", cat * 7919 + (query[0] ? 1 : 0)), view, rows * ch + 12);
  int r0 = off / ch, r1 = (off + view.h) / ch + 1;
  for (int r = r0; r <= r1; r++)
    for (int c = 0; c < cols; c++) {
      int k = r * cols + c;
      if (k >= nres) break;
      rect_t cell = {c * cw, view.y + 6 + r * ch - off, cw, ch};
      float pr;
      if (pick < 0 && ui_tile_logic(ui_id("sy-g", res[k]), cell, &pr)) { pick = res[k]; U.focus = 0; }
      else pr = 0;
      if (pr > 0.01f) rrect(&U.fb, cell.x + 4, cell.y + 2, cell.w - 8, cell.h - 4, 14, C_CARD2, (int)(pr * 255));
      char g[8];
      utf8(UDB_CP[res[k]], g);
      int gw = text_width(F_UI, 34, g);
      text(&U.fb, F_UI, 34, cell.x + cw / 2 - gw / 2, cell.y + 12, g, C_TEXT, 255);
    }
  if (!nres) text_center(&U.fb, F_UI, 20, view.y + 60, "No symbol with that name", C_MUTED, 255);
  clip_reset(&U.fb);

  /* detail card */
  if (pick >= 0) {
    int h = 330, y = U.fb.h - h;
    rect_a(&U.fb, 0, 40, W, U.fb.h - 40 - h, rgb(0, 0, 0), 150);
    if (U.pressed && U.py < y) { pick = -1; U.pressed = 0; return; }
    rrect(&U.fb, 0, y, W, h + 24, 24, C_CARD, 255);
    rect(&U.fb, W / 2 - 24, y + 10, 48, 4, C_LINE);
    char g[8];
    utf8(UDB_CP[pick], g);
    int gw = text_width(F_UI, 84, g);
    rrect(&U.fb, 20, y + 30, 120, 120, 24, C_CARD2, 255);
    text(&U.fb, F_UI, 84, 80 - gw / 2, y + 44, g, C_TEXT, 255);
    char nm[160];
    snprintf(nm, sizeof nm, "%s", UDB_NAMES + UDB_OFF[pick]);
    if (nm[0] >= 'a' && nm[0] <= 'z') nm[0] -= 32;
    int th = ui_wrap(156, y + 40, W - 176, nm, 21, C_TEXT, F_UI);
    char cp[24];
    snprintf(cp, sizeof cp, "U+%04X", (unsigned)UDB_CP[pick]);
    text(&U.fb, F_MONO, 15, 156, y + 48 + th, cp, C_MUTED, 255);
    int bw = W - 40;
    if (ui_button(ui_id("sy-type", 0), (rect_t){20, y + 172, bw, 52}, "Type it on the PC", B_ACCENT)) type_pc(g);
    if (ui_button(ui_id("sy-keep", 0), (rect_t){20, y + 234, bw, 52}, "Add to my keyboard's recent", B_NORMAL)) {
      ui_kb_remember(g);
      ui_toast("In the keyboard: \xe2\x98\xba then \xe2\x86\xba");
    }
  }
}

const app_t APP_SYMS = {"Symbols", "emoji · every symbol", 0, s_draw, s_enter, 0, s_back};

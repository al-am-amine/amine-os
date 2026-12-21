/* Keyboard: the phone becomes a Bluetooth keyboard for the paired computer.
 * All daemon traffic runs on a worker thread so typing never stalls a frame. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"
#include "hid.h"
#include "../third_party/monocypher/monocypher.h"

#define QN 64
static char q[QN][200];
static int qh, qt;
static pthread_mutex_t qm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qc = PTHREAD_COND_INITIALIZER;
static int started, connected = -1, live, sent_chars;
static char host[24] = "-", last[64];
static char compose[512];
static int os_sel, help;

static void enqueue(const char *line) {
  pthread_mutex_lock(&qm);
  if ((qt + 1) % QN != qh) {
    snprintf(q[qt], sizeof q[0], "%s", line);
    qt = (qt + 1) % QN;
    pthread_cond_signal(&qc);
  }
  pthread_mutex_unlock(&qm);
}

static void *worker(void *a) {
  (void)a;
  for (;;) {
    char line[200];
    pthread_mutex_lock(&qm);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 2;
    while (qh == qt) if (pthread_cond_timedwait(&qc, &qm, &ts)) break;
    int have = qh != qt;
    if (have) { memcpy(line, q[qh], sizeof line); qh = (qh + 1) % QN; }
    pthread_mutex_unlock(&qm);
    char r[96] = "";
    if (have) {
      if (hid_cmd(line, r, sizeof r)) snprintf(last, sizeof last, "keyboard service is not running");
      else if (!strncmp(r, "ERR not-connected", 17)) snprintf(last, sizeof last, "computer not connected");
      else if (!strncmp(r, "ERR", 3)) snprintf(last, sizeof last, "%s", r);
      else last[0] = 0;
      crypto_wipe(line, sizeof line); /* may hold typed secrets */
    }
    if (hid_cmd("STATUS\n", r, sizeof r) == 0 && !strncmp(r, "OK ", 3)) {
      connected = r[3] == '1';
      char *sp = strchr(r + 3, ' ');
      if (sp) { snprintf(host, sizeof host, "%s", sp + 1); host[strcspn(host, "\n")] = 0; }
    } else connected = -2;
  }
  return 0;
}

static void type_bytes(const char *s, int n) {
  /* TYPE takes hex; chunk so each request stays small */
  for (int i = 0; i < n; i += 80) {
    char line[200] = "TYPE ";
    int k = 5;
    for (int j = i; j < n && j < i + 80; j++) k += sprintf(line + k, "%02x", (unsigned char)s[j]);
    line[k++] = '\n';
    line[k] = 0;
    enqueue(line);
  }
}

static void key(const char *name) {
  char l[40];
  snprintf(l, sizeof l, "KEY %s\n", name);
  enqueue(l);
}

static void kb_enter(void) {
  if (!started) {
    pthread_t t;
    pthread_create(&t, 0, worker, 0);
    started = 1;
  }
  enqueue("STATUS\n");
  char r[32];
  if (hid_cmd("OS\n", r, sizeof r) == 0) os_sel = strstr(r, "linux") ? 1 : strstr(r, "mac") ? 2 : 0;
}

static void kb_leave(void) {
  live = 0;
  U.kb_raw = 0;
  U.kb_nev = 0;
  U.focus = 0;
}

static int kb_back(void) {
  if (live) { kb_leave(); return 1; }
  return 0;
}

static void kb_draw(void) {
  app_header("Keyboard");
  rect_t body = app_body();
  int W = U.fb.w, y = body.y + 10;

  /* connection card */
  uint32_t dot = connected == 1 ? C_GOOD : connected == -2 ? C_BAD : C_WARN;
  rrect(&U.fb, 14, y, W - 28, 92, 16, C_CARD, 255);
  circle(&U.fb, 40, y + 30, 7, dot, 255);
  if (connected == 1) circle(&U.fb, 40, y + 30, 12, dot, 60);
  text(&U.fb, F_UI, 22, 58, y + 18,
       connected == 1 ? "Connected" : connected == -2 ? "Service off" : connected == 0 ? "Not connected" : "Checking...", C_TEXT, 255);
  char sub[64];
  snprintf(sub, sizeof sub, "%s   AL-AM-AMINE", connected == 1 ? host : strcmp(host, "-") ? host : tr("no computer yet"));
  text(&U.fb, F_MONO, 15, 58, y + 50, sub, C_MUTED, 255);
  y += 104;

  int bw = (W - 28 - 16) / 3;
  if (ui_button(ui_id("k-con", 0), (rect_t){14, y, bw, 46}, "Connect", B_ACCENT)) { enqueue("CONNECT\n"); ui_toast("Connecting..."); }
  if (ui_button(ui_id("k-vis", 0), (rect_t){14 + bw + 8, y, bw, 46}, "Pair new", B_NORMAL)) {
    enqueue("DISCOVERABLE\n");
    system("/data/alm/bin/alm-hci scan 3 >/dev/null 2>&1");
    ui_toast("Visible as AL-AM-AMINE");
  }
  if (ui_button(ui_id("k-dis", 0), (rect_t){14 + 2 * (bw + 8), y, bw, 46}, "Disconnect", B_NORMAL)) enqueue("DISCONNECT\n");
  y += 58;

  if (last[0]) {
    text(&U.fb, F_UI, 17, 18, y, last, C_BAD, 255);
    y += 24;
  }

  /* the computer's system decides how symbols and other alphabets are typed */
  if (!live) {
    static const char *osl[] = {"Windows", "Linux", "Mac"};
    static const char *osn[] = {"win", "linux", "mac"};
    int cur = os_sel;
    int ni = ui_segmented(ui_id("k-os", 0), (rect_t){14, y, W - 28 - 52, 44}, osl, 3, cur);
    if (ni >= 0 && ni != cur) {
      os_sel = ni;
      char l[16];
      snprintf(l, sizeof l, "OS %s\n", osn[ni]);
      enqueue(l);
    }
    if (ui_button(ui_id("k-help", 0), (rect_t){W - 14 - 44, y, 44, 44}, "?", B_NORMAL)) help = !help;
    y += 52;
    if (help) {
      static const char *how[] = {
          "Symbols, emoji and Arabic use Windows' Unicode entry. Once, on the PC: open regedit, "
          "HKEY_CURRENT_USER\\Control Panel\\Input Method, add a String value EnableHexNumpad = 1, "
          "then sign out and in. Keep Num Lock on.",
          "Symbols, emoji and Arabic use Ctrl+Shift+U, which GTK and IBus apps (most of Linux) understand "
          "out of the box.",
          "Symbols, emoji and Arabic need the \"Unicode Hex Input\" input source: System Settings > Keyboard "
          "> Input Sources > +, then select it while typing from the phone."};
      int hh = ui_wrap(18, y, W - 36, how[os_sel], 17, C_MUTED, F_UI);
      y += hh + 10;
    }
  }

  /* live typing: every key goes straight to the computer */
  if (ui_button(ui_id("k-live", live), (rect_t){14, y, W - 28, 54}, live ? "Live typing ON - tap to stop" : "Live typing",
                live ? B_ACCENT : B_NORMAL)) {
    live = !live;
    U.kb_raw = live;
    U.kb_nev = 0;
    U.focus = live ? ui_id("k-livefocus", 0) : 0;
  }
  y += 64;
  if (live) {
    if (U.focus != ui_id("k-livefocus", 0)) { live = 0; U.kb_raw = 0; } /* keyboard dismissed */
    /* whole UTF-8 runs at once: a symbol is several bytes and must reach the
     * daemon in one TYPE so it can be typed as one character */
    int run = 0;
    for (int i = 0; i <= U.kb_nev; i++) {
      char c = i < U.kb_nev ? U.kb_ev[i] : 0;
      if (i == U.kb_nev || c == '\r' || c == 0x7f) {
        if (i > run) type_bytes(U.kb_ev + run, i - run);
        if (i < U.kb_nev) key(c == '\r' ? "ENTER" : "BKSP");
        run = i + 1;
      }
      sent_chars++;
    }
    U.kb_nev = 0;
  }

  /* shortcut grid */
  /* \x01: the names printed on a PC keyboard stay as they are in every language */
  static const char *lab[] = {"\x01" "Esc", "\x01" "Tab", "\x01" "Enter", "\x01" "Bksp", "\x01" "Up", "\x01" "Down",
                              "\x01" "Left", "\x01" "Right", "\x01" "Ctrl+C", "\x01" "Ctrl+V", "\x01" "Ctrl+A",
                              "\x01" "Alt+Tab", "\x01" "Win", "\x01" "Win+L", "\x01" "Home", "\x01" "End", "\x01" "F5",
                              "\x01" "Ctrl+Alt+Del"};
  static const char *nm[] = {"ESC", "TAB", "ENTER", "BKSP", "UP", "DOWN", "LEFT", "RIGHT", "CTRL_C", "CTRL_V",
                             "CTRL_A", "ALT_TAB", "WIN", "WIN_L", "HOME", "END", "F5", "CTRL_ALT_DEL"};
  int kbh = ui_kb_height();
  int avail = U.fb.h - kbh - y - 8;
  int cols = 4, gw = (W - 28 - (cols - 1) * 6) / cols, gh = 44;
  for (int i = 0; i < 18; i++) {
    int cx = 14 + (i % cols) * (gw + 6), cy = y + (i / cols) * (gh + 6);
    if (cy + gh > y + avail) break;
    if (ui_button(ui_id("k-s", i), (rect_t){cx, cy, i == 17 ? gw * 2 + 6 : gw, gh}, lab[i], i == 17 ? B_DANGER : B_LIST)) key(nm[i]);
  }
  y += ((18 + cols - 1) / cols) * (gh + 6) + 6;

  /* compose and send */
  if (!live && y + 100 < U.fb.h - kbh) {
    ui_field(ui_id("k-comp", 0), (rect_t){14, y, W - 28 - 96, 48}, compose, sizeof compose, "Text to type...", 0);
    if (ui_button(ui_id("k-send", 0), (rect_t){W - 14 - 88, y, 88, 48}, "Send", B_ACCENT) || U.kb_enter) {
      if (compose[0]) {
        type_bytes(compose, strlen(compose));
        memset(compose, 0, sizeof compose);
        ui_toast("Sent");
      }
    }
  }
  if (connected < 1 || qh != qt) U.animating = U.animating || qh != qt;
  static uint64_t poll;
  (void)poll;
  ui_wake(1000); /* repaint for status changes */
}

const app_t APP_KBD = {"Keyboard", "type on your PC", 0, kb_draw, kb_enter, kb_leave, kb_back, 0};

#include "ui.h"
#include "haptics.h"
#include "i18n.h"
#include "unidb.h"
#include "icons.h"
#include "settings.h"
#include "power.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

ui_t U;

#define MAXDEV 8
static struct pollfd pfd[MAXDEV];
static int ndev;
static int mt_x, mt_y, mt_touching, mt_slot;
static int sl_on[5], sl_new[5], sl_x[5], sl_y[5], sl_was[5];
static int last_y;
static uint64_t last_move_t;

/* Touch resampling. The panel reports the finger at its own rate, the screen
 * flips at its own: drawing the latest raw sample made a moving page step
 * 34 px, 0 px, 34 px... Each frame instead takes the finger position at
 * (frame time - 6 ms), interpolated between the two samples around it, so a
 * steady finger gives a steady page. Times come from the kernel's event stamps. */
#define NSAMP 8
static struct { int64_t us; int x, y; } samp[NSAMP];
static int nsamp;
static int64_t ev_us(const struct input_event *e) {
  struct timespec rt, mo;
  clock_gettime(CLOCK_REALTIME, &rt);
  clock_gettime(CLOCK_MONOTONIC, &mo);
  int64_t off = ((int64_t)rt.tv_sec - mo.tv_sec) * 1000000 + (rt.tv_nsec - mo.tv_nsec) / 1000;
  return (int64_t)e->time.tv_sec * 1000000 + e->time.tv_usec - off; /* event stamps are realtime */
}
static void samp_add(int64_t us, int x, int y) {
  if (nsamp && samp[(nsamp - 1) % NSAMP].us >= us) us = samp[(nsamp - 1) % NSAMP].us + 1;
  samp[nsamp % NSAMP].us = us; samp[nsamp % NSAMP].x = x; samp[nsamp % NSAMP].y = y;
  nsamp++;
}
static void resample(void) {
  if (nsamp < 2) return;
  struct timespec mo;
  clock_gettime(CLOCK_MONOTONIC, &mo);
  int64_t T = (int64_t)mo.tv_sec * 1000000 + mo.tv_nsec / 1000 - 6000;
  int last = (nsamp - 1) % NSAMP, prev = (nsamp - 2) % NSAMP;
  int64_t tl = samp[last].us, tp = samp[prev].us;
  int x, y;
  if (T >= tl) { /* past the newest sample: extrapolate a little, never far */
    int64_t ahead = T - tl;
    if (tl - tp > 40000 || ahead > 30000) { x = samp[last].x; y = samp[last].y; }
    else {
      if (ahead > 8000) ahead = 8000;
      float f = (float)ahead / (float)(tl - tp);
      x = samp[last].x + (int)lroundf((samp[last].x - samp[prev].x) * f);
      y = samp[last].y + (int)lroundf((samp[last].y - samp[prev].y) * f);
    }
  } else {
    int i = nsamp - 1, n = nsamp < NSAMP ? nsamp : NSAMP;
    while (n-- > 1 && samp[(i - 1) % NSAMP].us > T) i--;
    int a = (i - 1) % NSAMP, b = i % NSAMP;
    if (samp[a].us > T) { x = samp[a].x; y = samp[a].y; }
    else {
      float f = (float)(T - samp[a].us) / (float)(samp[b].us - samp[a].us);
      x = samp[a].x + (int)lroundf((samp[b].x - samp[a].x) * f);
      y = samp[a].y + (int)lroundf((samp[b].y - samp[a].y) * f);
    }
  }
  U.px = x; U.py = y;
}

int ui_init(void) {
  memset(&U, 0, sizeof U);
  if (fb_open(&U.fb)) return -1;
  DIR *d = opendir("/dev/input");
  struct dirent *e;
  int dbg_dir = d != 0, dbg_seen = 0, dbg_fail = 0;
  char dbg_name[8][48] = {{0}};
  while (d && (e = readdir(d)) && ndev < MAXDEV) {
    if (strncmp(e->d_name, "event", 5)) continue;
    dbg_seen++;
    char p[64];
    snprintf(p, sizeof p, "/dev/input/%s", e->d_name);
    char name[64] = {0};
    int fd = open(p, O_RDONLY | O_NONBLOCK);
    if (fd < 0) { dbg_fail++; continue; }
    ioctl(fd, EVIOCGNAME(sizeof name), name);
    if (ndev < 8) snprintf(dbg_name[ndev], 48, "%s:%s", e->d_name, name);
    if (strstr(name, "accelerometer")) { close(fd); continue; } /* handled by motion.c */
    /* Android evdev: the kernel holds a wakelock while events wait unread, so a
     * key that wakes the suspended phone is never lost before we read it */
    ioctl(fd, _IOW('E', 0x91, int), 1); /* EVIOCSSUSPENDBLOCK (the value is the argument) */
    pfd[ndev].fd = fd;
    pfd[ndev].events = POLLIN;
    ndev++;
  }
  if (d) closedir(d);
  if (access("/res/almdbg", F_OK) == 0) { /* on-screen diagnostic (debug builds) */
    usleep(2000000); /* let alm-usbd finish its sequence first */
    char line[96];
    fill(&U.fb, rgb(10, 12, 18));
    text_center(&U.fb, 0, 24, 90, "al-am-amine-os diagnostic", rgb(120, 230, 160), 255);
    snprintf(line, sizeof line, "/dev/input %s  nodes=%d  open=%d  fail=%d",
             dbg_dir ? "OK" : "MISSING", dbg_seen, ndev, dbg_fail);
    text_center(&U.fb, 0, 22, 150, line, rgb(220, 220, 120), 255);
    for (int i = 0; i < ndev && i < 6; i++)
      text_center(&U.fb, 0, 20, 190 + i * 34, dbg_name[i], rgb(200, 200, 215), 255);
    /* alm-usbd log (why adb did/didn't come up) */
    int lf = open("/dev/usbd.log", O_RDONLY);
    if (lf >= 0) {
      char buf[2048];
      int rn = read(lf, buf, sizeof buf - 1);
      close(lf);
      if (rn > 0) {
        buf[rn] = 0;
        int y = 190 + 7 * 34, ln = 0;
        char *s = buf;
        for (char *p = buf; *p && ln < 14; p++) {
          if (*p == '\n') {
            *p = 0;
            if (*s) { text_center(&U.fb, 0, 19, y, s, rgb(150, 200, 255), 255); y += 32; ln++; }
            s = p + 1;
          }
        }
      }
    } else {
      text_center(&U.fb, 0, 20, 190 + 7 * 34, "no /dev/usbd.log (alm-usbd did not run)", rgb(255, 150, 150), 255);
    }
    fb_present(&U.fb);
    usleep(6000000); /* 6 s to photograph */
  }
  U.screen_on = 1;
  U.off_wait_ms = -1;
  U.last_input = now_ms();
  U.t = now_ms();
  return 0;
}

void ui_screen(int on) {
  if (on == U.screen_on) return;
  U.screen_on = on;
  if (on) {
    pw_wake(); /* back from early suspend: wait until the panel is powered */
    fb_blank(&U.fb, 0);
    fb_backlight(S.brightness);
  } else {
    fb_backlight(0);
    fb_blank(&U.fb, 1);
    U.off_wait_ms = 0; /* the next wait returns at once so the owner picks the dark wait
                          (an idle time-out used to wait forever here and never suspend) */
  }
}

void ui_hold_awake(int on) {
  static int held;
  if (on == held) return;
  held = on;
  pw_hold("alm-shell", on);
}

/* Power: a short press toggles the screen, holding it opens the power menu.
 * Power + Volume down takes a screenshot. Volume keys repeat while held. */
static uint64_t pwr_t;
static int pwr_held, pwr_long, vdn_held, vup_held;

static void key_event(int code, int value) {
  if (code == KEY_POWER) {
    if (value == 1) {
      if (!U.screen_on) { ui_screen(1); pwr_held = 0; return; } /* waking never opens the menu */
      if (vdn_held) { U.key = K_SHOT; pwr_held = 0; return; }   /* Power + Vol- : screenshot */
      if (vup_held) { U.key = K_BRIGHT; pwr_held = 0; return; } /* Power + Vol+ : brightness */
      pwr_held = 1; pwr_long = 0; pwr_t = now_ms();
    } else if (value == 0) {
      if (pwr_held && !pwr_long) ui_screen(0);
      pwr_held = 0;
    }
    return;
  }
  if (code == KEY_VOLUMEDOWN) vdn_held = value != 0;
  if (code == KEY_VOLUMEUP) vup_held = value != 0;
  /* the two volume keys together: mute (fires once, on the second key down) */
  if (code == KEY_VOLUMEDOWN && value == 1 && vup_held) { U.key = K_MUTE; return; }
  if (code == KEY_VOLUMEUP && value == 1 && vdn_held) { U.key = K_MUTE; return; }
  /* a volume key while Power is held: a chord, not a volume change */
  if (code == KEY_VOLUMEDOWN && value == 1 && pwr_held) { U.key = K_SHOT; pwr_held = 0; return; }
  if (code == KEY_VOLUMEUP && value == 1 && pwr_held) { U.key = K_BRIGHT; pwr_held = 0; return; }
  int repeatable = code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN;
  if (value != 1 && !(value == 2 && repeatable)) return;
  int k = K_NONE;
  switch (code) {
    case KEY_BACK: k = K_BACK; break;
    case KEY_HOME: k = K_HOME; break;
    case KEY_MENU: k = K_MENU; break;
    case KEY_VOLUMEUP: k = K_VOLUP; break;
    case KEY_VOLUMEDOWN: k = K_VOLDN; break;
  }
  if (!U.screen_on) {
    if (k == K_HOME) ui_screen(1); /* home wakes the screen too */
    return;
  }
  U.key = k;
}

/* extra descriptors (terminal pty, sockets) wake the UI loop too */
static int xfd[8], nxfd;
void ui_watch_fd(int fd, int on) {
  for (int i = 0; i < nxfd; i++)
    if (xfd[i] == fd) { if (!on) xfd[i] = xfd[--nxfd]; return; }
  if (on && nxfd < 8) xfd[nxfd++] = fd;
}

int ui_wait(int timeout_ms) {
  struct pollfd all[MAXDEV + 8];
  memcpy(all, pfd, sizeof(struct pollfd) * ndev);
  for (int i = 0; i < nxfd; i++) all[ndev + i] = (struct pollfd){xfd[i], POLLIN, 0};
  if (pwr_held && !pwr_long) { /* wake when the hold becomes a long press */
    int left = 550 - (int)(now_ms() - pwr_t);
    if (left < 0) left = 0;
    if (timeout_ms < 0 || left < timeout_ms) timeout_ms = left;
  }
  int r = poll(all, ndev + (U.screen_on ? nxfd : 0), U.screen_on || pwr_held ? timeout_ms : U.off_wait_ms);
  for (int i = 0; i < ndev; i++) pfd[i].revents = all[i].revents;
  /* asleep and an event came in: hold the phone awake before reading it (the
   * kernel lets go once the queue is empty); the shell loop releases it */
  if (!U.screen_on && r > 0) ui_hold_awake(1);
  int any = 0, xany = 0; /* descriptor activity wakes the loop but is not user input */
  for (int i = 0; i < nxfd && U.screen_on; i++) if (all[ndev + i].revents) xany = 1;
  for (int i = 0; i < ndev && r > 0; i++) {
    if (!(pfd[i].revents & POLLIN)) continue;
    struct input_event ev[32];
    ssize_t n;
    while ((n = read(pfd[i].fd, ev, sizeof ev)) > 0) {
      for (int j = 0; j < (int)(n / sizeof ev[0]); j++) {
        struct input_event *e = &ev[j];
        any = 1;
        if (e->type == EV_KEY) {
          if (e->code == BTN_TOUCH) continue;
          key_event(e->code, e->value);
        } else if (e->type == EV_ABS) {
          if (e->code == ABS_MT_SLOT) mt_slot = e->value;
          if (mt_slot >= 0 && mt_slot < 5) {
            if (e->code == ABS_MT_TRACKING_ID) { sl_on[mt_slot] = e->value >= 0; if (e->value >= 0) sl_new[mt_slot] = 1; }
            else if (e->code == ABS_MT_POSITION_X) sl_x[mt_slot] = e->value;
            else if (e->code == ABS_MT_POSITION_Y) sl_y[mt_slot] = e->value;
          }
          if (e->code == ABS_MT_SLOT) {}
          else if (mt_slot == 0 && e->code == ABS_MT_TRACKING_ID) mt_touching = e->value >= 0;
          else if (mt_slot == 0 && e->code == ABS_MT_POSITION_X) mt_x = e->value;
          else if (mt_slot == 0 && e->code == ABS_MT_POSITION_Y) mt_y = e->value;
        } else if (e->type == EV_SYN && e->code == SYN_REPORT && U.screen_on) {
          int64_t eus = ev_us(e);
          uint64_t t = eus > 0 ? (uint64_t)(eus / 1000) : now_ms();
          for (int k = 0; k < 5; k++) { /* every finger: start, move, lift -> tap */
            if (sl_on[k]) {
              if (sl_new[k] || !sl_was[k]) { U.fsx[k] = sl_x[k]; U.fsy[k] = sl_y[k]; U.ft0[k] = t; sl_new[k] = 0; }
              U.fx[k] = sl_x[k]; U.fy[k] = sl_y[k];
            } else if (sl_was[k] && U.ntap < 8) {
              U.tap[U.ntap].x = U.fx[k]; U.tap[U.ntap].y = U.fy[k];
              U.tap[U.ntap].sx = U.fsx[k]; U.tap[U.ntap].sy = U.fsy[k]; U.tap[U.ntap].t0 = U.ft0[k];
              U.ntap++;
            }
            sl_was[k] = sl_on[k];
            U.fdown[k] = sl_on[k];
          }
          if (mt_touching && !U.down) {
            U.down = 1; U.pressed = 1;
            U.sx = mt_x; U.sy = mt_y; U.moved = 0; U.vy = 0;
            last_y = mt_y; last_move_t = t;
            nsamp = 0;
          } else if (!mt_touching && U.down) {
            U.down = 0; U.released = 1;
            if (t - last_move_t > 60) U.vy = 0; /* finger paused before lifting: no fling */
          }
          if (mt_touching) {
            /* sample velocity over >= 8 ms windows: bursts of events in the
               same millisecond would otherwise give absurd speeds */
            if (t >= last_move_t + 8) {
              float v = (float)(mt_y - last_y) / (float)(t - last_move_t);
              if (v > 4) v = 4;
              if (v < -4) v = -4;
              U.vy = U.vy * 0.4f + v * 0.6f;
              last_y = mt_y; last_move_t = t;
            }
            U.px = mt_x; U.py = mt_y;
            samp_add(eus > 0 ? eus : (int64_t)t * 1000, mt_x, mt_y);
            if (abs(U.px - U.sx) > 12 || abs(U.py - U.sy) > 12) U.moved = 1;
          }
        }
      }
    }
  }
  if (pwr_held && !pwr_long && now_ms() - pwr_t >= 550 && U.screen_on) { pwr_long = 1; U.key = K_PWRMENU; any = 1; }
  if (any) U.last_input = now_ms();
  return any || xany;
}

static int kb_enter_next;
static int trace_on = -1;
static uint64_t last_frame_end;

void ui_wake(int ms) { if (ms > 0 && (!U.wake_ms || ms < U.wake_ms)) U.wake_ms = ms; }

void ui_begin(void) {
  U.wake_ms = 0;
  uint64_t t = now_ms();
  /* Animations step by the frames the panel actually shows, not by the UI
   * clock. The flip thread keeps one frame queued, so after a pause the UI runs
   * ahead at ~11 ms a frame while the panel still shows one frame per 16.7 ms:
   * stepping by wall time then moved things in uneven jumps. Each frame is shown
   * one refresh after the last unless we were late, so round to whole periods. */
  uint64_t real = t - U.t;
  if (real < 60) {
    static float acc;
    int n = (int)(real / 16.667f + 0.5f);
    if (n < 1) n = 1;
    float q = n * 16.667f + acc;
    U.dt = (uint64_t)q;
    acc = q - (float)U.dt;
  } else U.dt = 17; /* the first frame after a pause (the UI sleeps when nothing moves) starts the
                     * motion: one refresh, not 50 ms, which threw a pill or a page 2/3 of the way
                     * in one frame; a slow frame mid-motion also steps one refresh (a jump would
                     * read as a glitch, a slightly longer motion does not) */
  U.t = t;
  if (trace_on < 0) { extern int prof_on; trace_on = getenv("ALM_TRACE") != 0; prof_on = trace_on; }
  if (U.down && U.moved) resample();
  U.animating = 0;
  /* the keyboard is drawn after the widgets, so Enter is delivered next frame */
  U.kb_enter = kb_enter_next;
  kb_enter_next = 0;
  clip_reset(&U.fb);
  ui_rtl(ui_lang == LANG_AR);
}

/* Right-to-left: the layout is mirrored at the drawing layer (gfx) and the
 * pointer is mirrored here, so every widget keeps its left-to-right logic.
 * Input arrives in screen coordinates; ui_end() returns to them. */
static int pts_mirrored;
static void flip_points(void) {
  int W = U.fb.w;
  U.px = W - U.px; U.sx = W - U.sx;
  for (int k = 0; k < 5; k++) { U.fx[k] = W - U.fx[k]; U.fsx[k] = W - U.fsx[k]; }
  for (int i = 0; i < U.ntap && i < 8; i++) { U.tap[i].x = W - U.tap[i].x; U.tap[i].sx = W - U.tap[i].sx; }
}
void ui_rtl(int on) {
  on = !!on;
  if (on != pts_mirrored) { flip_points(); pts_mirrored = on; }
  U.fb.mirror = on;
}
int ui_rtl_now(void) { return U.fb.mirror; }

unsigned ui_id(const char *s, int n) {
  unsigned h = 2166136261u ^ (unsigned)n * 16777619u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h ? h : 1;
}

int ui_hit(rect_t r) {
  int x = U.px - U.fb.ox, y = U.py - U.fb.oy;
  if (U.fb.ox || U.fb.oy) { /* translated layer: only interactive when settled */ }
  return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h && U.py >= U.fb.cy0 && U.py < U.fb.cy1;
}

static int kb_top(void) { return U.fb.h - ui_kb_height(); }

/* is the pointer over the on-screen keyboard? (widgets below it must ignore it) */
static int over_kb(void) { return U.kb_visible && U.py >= kb_top(); }

float ease_out(float t) { return t <= 0 ? 0 : t >= 1 ? 1 : 1 - (1 - t) * (1 - t) * (1 - t); }

/* per-id animated values */
#define NANIM 256
static struct { unsigned id; float v; uint64_t seen; } anims[NANIM];

float ui_anim(unsigned id, float target, float speed) {
  int slot = -1, oldest = 0;
  for (int i = 0; i < NANIM; i++) {
    if (anims[i].id == id) { slot = i; break; }
    if (anims[i].seen < anims[oldest].seen) oldest = i;
  }
  if (slot < 0) {
    slot = oldest;
    anims[slot].id = id;
    anims[slot].v = target;
  }
  anims[slot].seen = U.t;
  float k = 1 - expf(-speed * U.dt / 1000.0f);
  anims[slot].v += (target - anims[slot].v) * k;
  if (fabsf(target - anims[slot].v) > 0.002f) U.animating = 1;
  else anims[slot].v = target;
  return anims[slot].v;
}

/* jump an animated value to v (no motion) */
float ui_anim_set(unsigned id, float v) {
  ui_anim(id, v, 0);
  for (int i = 0; i < NANIM; i++) if (anims[i].id == id) { anims[i].v = v; break; }
  return v;
}

/* button: press feedback is an animated highlight; click fires on release inside */
/* press timing for the active widget, so a button or tile can tell a long press */
static struct { unsigned id; uint64_t t0; int done; } hold;
#define LONGPRESS_MS 500

int ui_button(unsigned id, rect_t r, const char *label, int style) { return ui_button_lp(id, r, label, style, 0); }

int ui_button_lp(unsigned id, rect_t r, const char *label, int style, int *lp) {
  int clicked = 0;
  if (lp) *lp = 0;
  if (U.pressed && ui_hit(r) && !over_kb() && !U.active) { U.active = id; hold.id = id; hold.t0 = U.t; hold.done = 0; }
  int held = U.active == id && U.down && ui_hit(r) && !U.moved;
  if (lp && held && hold.id == id && !hold.done && U.t - hold.t0 >= LONGPRESS_MS) { hold.done = 1; *lp = 1; hap(HAP_LONG); }
  if (lp && held && !hold.done) U.animating = 1; /* keep redrawing so the hold can mature */
  if (U.released && U.active == id) {
    if (ui_hit(r) && !U.moved && !(hold.id == id && hold.done)) { clicked = 1; hap(HAP_TAP); }
    U.active = 0;
  }
  float hv = ui_anim(id, held ? 1.0f : 0.0f, held ? 40 : 10);
  int rad = r.h >= 44 ? 14 : 10;
  if (style == B_ACCENT) {
    /* one solid accent; a press darkens it like ink under a finger */
    rrect(&U.fb, r.x, r.y, r.w, r.h, rad, mix(C_ACC, C_ACC2, (int)(hv * 110)), 255);
  } else if (style != B_GHOST || hv > 0.01f) {
    uint32_t base = style == B_DANGER ? rgb(62, 22, 28) : style == B_GHOST ? C_BG : C_CARD;
    uint32_t fill_c = mix(base, style == B_DANGER ? rgb(96, 30, 38) : C_CARD2, (int)(hv * 220));
    rrect(&U.fb, r.x, r.y, r.w, r.h, rad, fill_c, style == B_GHOST ? (int)(hv * 255) : 255);
  }
  uint32_t tc = style == B_DANGER ? C_BAD : style == B_ACCENT ? rgb(4, 14, 30) : C_TEXT;
  float px = r.h >= 44 ? 19 : 17;
  /* a label that starts with \x01 is a name to keep as written (PC key names) */
  int raw = label[0] == '\x01';
  if (raw) label++;
  if (raw) {
    int tw = text_width_raw(F_UI, px, label);
    text_raw(&U.fb, F_UI, px, style == B_LIST ? r.x + 16 : r.x + (r.w - tw) / 2, r.y + (r.h - (int)(px * 1.2f)) / 2, label, tc, 255);
  } else if (style == B_LIST) {
    text(&U.fb, F_UI, px, r.x + 16, r.y + (r.h - (int)(px * 1.2f)) / 2, label, tc, 255);
  } else if (!strcmp(label, "‹")) { /* back chevron: drawn, not a glyph */
    icon_draw(&U.fb, IC_BACK, r.x + r.w / 2, r.y + r.h / 2, 24, C_TEXT, 255);
  } else {
    if (U.fb.mirror && !strcmp(label, "›")) label = "‹"; /* "next" points the reading way */
    int tw = text_width(F_UI, px, label);
    text(&U.fb, F_UI, px, r.x + (r.w - tw) / 2, r.y + (r.h - (int)(px * 1.2f)) / 2, label, tc, 255);
  }
  return clicked;
}

/* ----------------------------------------------------------- design kit */

/* iOS-style switch, 58x34; returns 1 when flipped */
int ui_toggle(unsigned id, int x, int y, int *v) {
  rect_t r = {x - 8, y - 8, 58 + 16, 34 + 16}; /* generous hit area */
  int flipped = 0;
  if (U.pressed && ui_hit(r) && !over_kb() && !U.active) U.active = id;
  if (U.released && U.active == id) {
    if (ui_hit(r) && !U.moved) { *v = !*v; flipped = 1; hap(HAP_TOGGLE); }
    U.active = 0;
  }
  float k = ui_anim(id, *v ? 1 : 0, 16);
  uint32_t off_c = C_CARD2;
  rrect(&U.fb, x, y, 58, 34, 17, off_c, 255);
  if (k > 0.01f) {
    rrect(&U.fb, x, y, 58, 34, 17, C_ACC, (int)(k * 255));
  }
  int kx = x + 17 + (int)(k * 24);
  circle(&U.fb, kx, y + 18, 14, rgb(0, 0, 0), 60);  /* knob shadow */
  circle(&U.fb, kx, y + 17, 14, rgb(250, 248, 252), 255);
  return flipped;
}

/* segmented control with a sliding highlight; returns the (possibly new) index */
int ui_segmented(unsigned id, rect_t r, const char **labels, int n, int cur) {
  rrect(&U.fb, r.x, r.y, r.w, r.h, 14, C_CARD, 255);
  int w = (r.w - 8) / n, sel = cur;
  for (int i = 0; i < n; i++) {
    rect_t c = {r.x + 4 + i * w, r.y + 4, w, r.h - 8};
    unsigned cid = id + 1 + i;
    if (U.pressed && ui_hit(c) && !over_kb() && !U.active) U.active = cid;
    if (U.released && U.active == cid) {
      if (ui_hit(c) && !U.moved) sel = i;
      U.active = 0;
    }
  }
  if (sel != cur) hap(HAP_TICK);
  /* No option selected (an EQ moved by hand): the pill is hidden and stays where it
   * was. It used to keep sliding towards the first option unseen, then reappear
   * there and sweep across every option to the one picked. Coming back from no
   * selection it appears in place; between two options it slides, at most ~200 ms. */
  static struct { unsigned id; int cur; } last[16];
  int li = 0;
  while (li < 15 && last[li].id && last[li].id != id) li++;
  int was = last[li].id == id ? last[li].cur : cur;
  last[li].id = id;
  last[li].cur = cur;
  /* its own animation slot: a slider or toggle given the same name (Audio had a "pre" preset
   * row and a "pre" Preamp slider) animated the same value, pulling the pill between options */
  unsigned aid = id ^ 0x5e6a11edu;
  float pos = cur < 0 ? 0 : was < 0 ? ui_anim_set(aid, (float)cur) : ui_anim(aid, (float)cur, 22);
  if (cur >= 0) {
    int px = r.x + 4 + (int)(pos * w);
    rrect(&U.fb, px, r.y + 4, w, r.h - 8, 11, C_ACC, 255);
  }
  for (int i = 0; i < n; i++) {
    float on = 1 - fabsf(pos - i);
    if (on < 0) on = 0;
    uint32_t tc = mix(C_MUTED, rgb(4, 14, 30), cur >= 0 ? (int)(on * 255) : 0);
    int tw = text_width(F_UI, 20, labels[i]);
    text(&U.fb, F_UI, 20, r.x + 4 + i * w + (w - tw) / 2, r.y + (r.h - 20) / 2, labels[i], tc, 255);
  }
  return sel;
}

/* grouped section: small caps title above a rounded card of rows */
void ui_section_title(int x, int y, const char *t) {
  t = tr(t); /* translate first: an upper-cased English title is no longer in the catalogue */
  char up[64];
  int i = 0;
  for (; t[i] && i < 63; i++) up[i] = t[i] >= 'a' && t[i] <= 'z' ? t[i] - 32 : t[i];
  up[i] = 0;
  text(&U.fb, F_UI, 18, x, y, up, C_MUTED, 255);
}

void ui_card(rect_t r) {
  rrect(&U.fb, r.x, r.y, r.w, r.h, 16, C_CARD, 255);
}

/* one row inside a card: optional icon, title, right-side value, optional chevron.
 * Returns 1 when tapped (only if `tappable`). Height is r.h (56 recommended). */
int ui_row(unsigned id, rect_t r, int icon, uint32_t icon_tint, const char *title, const char *value, int tappable,
           int divider) {
  int clicked = 0;
  float hv = 0;
  if (tappable) {
    if (U.pressed && ui_hit(r) && !over_kb() && !U.active) U.active = id;
    int held = U.active == id && U.down && ui_hit(r) && !U.moved;
    if (U.released && U.active == id) {
      if (ui_hit(r) && !U.moved) { clicked = 1; hap(HAP_TAP); }
      U.active = 0;
    }
    hv = ui_anim(id, held ? 1.0f : 0.0f, held ? 40 : 10);
    if (hv > 0.01f) rect_a(&U.fb, r.x, r.y, r.w, r.h, C_CARD2, (int)(hv * 255));
  }
  int tx = r.x + 18;
  if (icon) {
    rrect(&U.fb, r.x + 14, r.y + (r.h - 34) / 2, 34, 34, 10, icon_tint, 255);
    icon_draw(&U.fb, icon, r.x + 31, r.y + r.h / 2, 20, rgb(255, 255, 255), 245);
    tx = r.x + 62;
  }
  text(&U.fb, F_UI, 21, tx, r.y + (r.h - 22) / 2, title, C_TEXT, 255);
  int rx = r.x + r.w - 18;
  if (tappable) {
    /* chevron */
    int cx = rx - 4, cy = r.y + r.h / 2;
    for (int i = 0; i < 6; i++) {
      rect_a(&U.fb, cx - 6 + i, cy - 6 + i, 2, 2, C_MUTED, 255);
      rect_a(&U.fb, cx - 6 + i, cy + 5 - i, 2, 2, C_MUTED, 255);
    }
    rx -= 22;
  }
  if (value && *value) {
    int vw = text_width(F_UI, 19, value);
    int maxw = r.w - (tx - r.x) - 40 - text_width(F_UI, 21, title);
    if (vw <= maxw || maxw < 40) text(&U.fb, F_UI, 19, rx - vw, r.y + (r.h - 20) / 2, value, C_MUTED, 255);
    else { /* too long: keep the end visible */
      char tmp[96];
      snprintf(tmp, sizeof tmp, "%s", value);
      int n = strlen(tmp);
      char *s = tmp;
      while (n > 2 && text_width(F_UI, 19, s) > maxw) { s++; n--; }
      if (s != tmp) { s[0] = '.'; s[1] = '.'; }
      text(&U.fb, F_UI, 19, rx - text_width(F_UI, 19, s), r.y + (r.h - 20) / 2, s, C_MUTED, 255);
    }
  }
  if (divider) rect(&U.fb, tx, r.y + r.h - 1, r.x + r.w - tx, 1, C_LINE);
  return clicked;
}

int ui_tile_logic(unsigned id, rect_t r, float *press) {
  int clicked = 0;
  if (U.pressed && ui_hit(r) && !over_kb() && !U.active) U.active = id;
  int held = U.active == id && U.down && ui_hit(r) && !U.moved;
  if (U.released && U.active == id) {
    if (ui_hit(r) && !U.moved) clicked = 1;
    U.active = 0;
  }
  if (clicked) hap(HAP_TAP);
  *press = ui_anim(id, held ? 1.0f : 0.0f, held ? 40 : 9);
  return clicked;
}

/* app tile: a plain card with a solid icon; a press sinks it slightly */
void ui_tile_paint(fb_t *fb, rect_t r, const char *title, const char *sub, uint32_t c0, uint32_t c1, float hv) {
  int inset = (int)(hv * 4);
  rect_t q = {r.x + inset, r.y + inset, r.w - inset * 2, r.h - inset * 2};
  rrect(fb, q.x, q.y, q.w, q.h, 18, mix(C_CARD, C_CARD2, (int)(hv * 255)), 255);
  (void)c1;
  int is = 50; /* icon squircle */
  rrect(fb, q.x + 14, q.y + 14, is, is, 15, c0, 255);
  int ic = icon_for(title);
  if (ic) icon_draw(fb, ic, q.x + 14 + is / 2, q.y + 14 + is / 2, 28, rgb(255, 255, 255), 245);
  else {
    char ini[2] = {title[0], 0};
    int iw = text_width(F_UI, 27, ini);
    text(fb, F_UI, 27, q.x + 14 + is / 2 - iw / 2, q.y + 24, ini, rgb(255, 255, 255), 235);
  }
  text(fb, F_UI, 24, q.x + 16, q.y + q.h - 56, title, C_TEXT, 255);
  text(fb, F_UI, 17, q.x + 16, q.y + q.h - 28, sub, C_MUTED, 255);
}

int ui_tile(unsigned id, rect_t r, const char *title, const char *sub, uint32_t tint) {
  float hv;
  int clicked = ui_tile_logic(id, r, &hv);
  ui_tile_paint(&U.fb, r, title, sub, tint, tint, hv);
  return clicked;
}

/* kinetic scroll region */
#define NSCROLL 32
static struct { unsigned id; float off, vel; int drag_base; } scrolls[NSCROLL];

static int scroll_slot(unsigned id) {
  int i, s = 0;
  for (i = 0; i < NSCROLL; i++) if (scrolls[i].id == id || !scrolls[i].id) { s = i; break; }
  if (i == NSCROLL) s = id % NSCROLL;
  if (scrolls[s].id != id) { scrolls[s].id = id; scrolls[s].off = 0; scrolls[s].vel = 0; }
  return s;
}

int ui_scroll(unsigned id, rect_t view, int content_h) { return ui_scroll_ex(id, view, content_h, 1); }

static int scroll_slot(unsigned id);
void ui_scroll_bar(unsigned id, rect_t view, int content_h) {
  int s = scroll_slot(id);
  float maxoff = content_h > view.h ? content_h - view.h : 0;
  float off = scrolls[s].off;
  if (maxoff <= 0) return;
  int bh = view.h * view.h / content_h;
  int by = view.y + (int)((view.h - bh) * (off < 0 ? 0 : off > maxoff ? 1 : off / maxoff));
  int on = U.scroll_owner == id || scrolls[s].vel != 0;
  float a = ui_anim(id ^ 0x5ca1ab1e, on ? 1 : 0, on ? 20 : 4);
  if (a > 0.02f) rrect(&U.fb, view.x + view.w - 5, by, 3, bh, 1, C_MUTED, (int)(a * 150)); /* only while moving */
}

int ui_scroll_ex(unsigned id, rect_t view, int content_h, int draw_bar) {
  int s = scroll_slot(id);
  float maxoff = content_h > view.h ? content_h - view.h : 0;
  float *off = &scrolls[s].off, *vel = &scrolls[s].vel;
  if (U.pressed && ui_hit(view) && !over_kb()) *vel = 0; /* touching stops a fling */
  /* claim the gesture once it is clearly vertical; afterwards keep it whatever
     direction the finger takes (going back past the start used to drop it) */
  if (U.down && U.moved && !U.scroll_owner && abs(U.py - U.sy) > abs(U.px - U.sx) &&
      U.sx >= view.x + U.fb.ox && U.sx < view.x + view.w + U.fb.ox && U.sy >= view.y && U.sy < view.y + view.h) {
    U.scroll_owner = id;
    U.active = 0;                                  /* cancel any pending button press */
    scrolls[s].drag_base = (int)*off + (U.py - U.sy); /* no jump by the touch slop */
  }
  if (U.down && U.scroll_owner == id) {
    float o = scrolls[s].drag_base - (U.py - U.sy);
    if (o < 0) o *= 0.4f;                          /* rubber band */
    if (o > maxoff) o = maxoff + (o - maxoff) * 0.4f;
    *off = o;
  } else {
    if (U.released && U.scroll_owner == id) { *vel = -U.vy * 1.1f; U.scroll_owner = 0; }
    if (!isfinite(*vel) || *vel > 5 || *vel < -5) *vel = isfinite(*vel) && *vel < 0 ? -5 : (isfinite(*vel) ? 5 : 0);
    if (*vel != 0) {
      *off += *vel * U.dt;
      *vel *= powf(0.995f, (float)U.dt); /* friction */
      if (fabsf(*vel) < 0.02f) *vel = 0;
      U.animating = 1;
    }
    /* keep the field being typed in above the keyboard */
    if (U.focus && U.t - U.field_t < 100 && U.field_top >= view.y - 4 && U.field_bot > view.y + view.h - 10 &&
        U.scroll_owner != id) {
      float tgt = *off + (U.field_bot - (view.y + view.h - 16));
      if (tgt > maxoff) tgt = maxoff;
      if (tgt > *off) { *off += (tgt - *off) * (1 - expf(-16.0f * (float)U.dt / 1000.0f)) + 0.5f; U.animating = 1; }
    }
    if (*off < 0 || *off > maxoff) { /* spring back */
      float tgt = *off < 0 ? 0 : maxoff;
      *off += (tgt - *off) * (1 - expf(-14.0f * (float)U.dt / 1000.0f));
      *vel *= 0.5f;
      if (fabsf(*off - tgt) < 0.5f) *off = tgt;
      else U.animating = 1;
    }
  }
  /* never let the offset escape the content, whatever happened above */
  if (!isfinite(*off)) { *off = 0; *vel = 0; }
  if (*off < -view.h / 2) *off = -view.h / 2;
  if (*off > maxoff + view.h / 2) *off = maxoff + view.h / 2;
  if (draw_bar) ui_scroll_bar(id, view, content_h);
  if (trace_on > 0 && (U.scroll_owner == id || *vel != 0)) fprintf(stderr, "scroll %08x off=%.1f vel=%.3f h=%d\n", id, *off, *vel, content_h);
  return (int)*off;
}

void ui_label(int x, int y, const char *s, float px, uint32_t c) { text(&U.fb, F_UI, px, x, y, s, c, 255); }

/* word-wrapped text; returns height used */
/* Word wrap. Line breaks are found once per (text, width, size, font) and
 * remembered: measuring every prefix again each frame cost thousands of glyph
 * lookups and pushed long pages past the 16 ms frame budget. Lines outside the
 * clip are not drawn at all. */
#define WRAP_CACHE 32
#define WRAP_LINES 48
static struct { uint32_t hash; int w, size, font, n; unsigned short cut[WRAP_LINES]; } wraps[WRAP_CACHE];
static int wrap_next;

static uint32_t str_hash(const char *s) {
  uint32_t h = 2166136261u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}

int ui_wrap(int x, int y, int w, const char *s, float px, uint32_t c, int font) {
  s = tr(s); /* translate the whole text before it is cut into lines */
  int lh = (int)(px * 1.35f), size = (int)(px * 4);
  uint32_t h = str_hash(s);
  int slot = -1;
  for (int i = 0; i < WRAP_CACHE; i++)
    if (wraps[i].hash == h && wraps[i].w == w && wraps[i].size == size && wraps[i].font == font) { slot = i; break; }
  if (slot < 0) {
    slot = wrap_next++ % WRAP_CACHE;
    wraps[slot].hash = h; wraps[slot].w = w; wraps[slot].size = size; wraps[slot].font = font;
    int n = 0;
    const char *p = s;
    while (*p && n < WRAP_LINES) {
      /* grow the line glyph by glyph, adding widths instead of re-measuring */
      int len = 0, last_space = -1, width = 0;
      char ch[8];
      int shaped = 0; /* Arabic letters change width when joined: measure whole words */
      for (const unsigned char *q = (const unsigned char *)p; *q && *q != '\n'; q++) if (*q >= 0xD8 && *q <= 0xDB) { shaped = 1; break; }
      if (shaped) {
        char buf[512];
        while (p[len] && p[len] != '\n') {
          int e = len;
          while (p[e] == ' ') e++;
          while (p[e] && p[e] != ' ' && p[e] != '\n') e++;
          int n = e < (int)sizeof buf ? e : (int)sizeof buf - 1;
          memcpy(buf, p, n); buf[n] = 0;
          if (text_width_raw(font, px, buf) > w && len > 0) break;
          if (p[len] == ' ') last_space = len;
          else if (len) last_space = len;
          len = e;
        }
        if (!p[len] || p[len] == '\n') last_space = -1;
      } else
      while (p[len] && p[len] != '\n') {
        int cl = 1;
        unsigned char b0 = (unsigned char)p[len];
        if (b0 >= 0xF0) cl = 4; else if (b0 >= 0xE0) cl = 3; else if (b0 >= 0xC0) cl = 2;
        memcpy(ch, p + len, cl); ch[cl] = 0;
        int cw = text_width_raw(font, px, ch);
        if (width + cw > w && len > 0) break;
        if (p[len] == ' ') last_space = len;
        width += cw;
        len += cl;
      }
      int cut = len;
      if (p[len] && p[len] != '\n' && last_space > 0) cut = last_space;
      if (cut == 0) cut = len > 0 ? len : 1;
      p += cut;
      while (*p == ' ') p++;
      if (*p == '\n') p++;
      wraps[slot].cut[n++] = (unsigned short)(p - s);
    }
    wraps[slot].n = n;
  }
  char line[512];
  int from = 0, yy = y;
  for (int i = 0; i < wraps[slot].n; i++) {
    int to = wraps[slot].cut[i];
    int sy = yy + U.fb.oy;
    if (sy + lh >= U.fb.cy0 && sy < U.fb.cy1) { /* visible */
      int n = to - from;
      while (n > 0 && (s[from + n - 1] == ' ' || s[from + n - 1] == '\n')) n--;
      if (n > (int)sizeof line - 1) n = sizeof line - 1;
      memcpy(line, s + from, n);
      line[n] = 0;
      text_raw(&U.fb, font, px, x, yy, line, c, 255);
    }
    yy += lh;
    from = to;
  }
  return yy - y;
}

/* single-line text field; tapping focuses it and raises the keyboard */
int ui_field(unsigned id, rect_t r, char *buf, int cap, const char *hint, int secret) {
  if (U.pressed && ui_hit(r) && !over_kb()) {
    U.focus = id;
    U.kb_buf = buf;
    U.kb_cap = cap;
  }
  int f = U.focus == id;
  if (f) { U.field_top = r.y + U.fb.oy; U.field_bot = r.y + r.h + U.fb.oy; U.field_t = U.t; }
  float fv = ui_anim(id ^ 0x55, f ? 1 : 0, 14);
  rrect(&U.fb, r.x, r.y, r.w, r.h, 10, C_CARD, 255);
  rrect(&U.fb, r.x, r.y + r.h - 2, r.w, 2, 1, mix(C_LINE, C_ACC, (int)(fv * 255)), 255);
  char shown[256];
  if (secret) {
    int n = strlen(buf);
    if (n > 60) n = 60;
    shown[0] = 0;
    for (int i = 0; i < n; i++) strcat(shown, "•");
  } else snprintf(shown, sizeof shown, "%s", buf);
  int ty = r.y + (r.h - 24) / 2;
  if (!buf[0] && hint) text(&U.fb, F_UI, 22, r.x + 14, ty, hint, C_MUTED, 255);
  int end = text(&U.fb, F_UI, 22, r.x + 14, ty, shown, C_TEXT, 255);
  if (f && (U.t / 500) % 2 == 0) rect(&U.fb, end + 1, ty + 2, 2, 22, C_ACC);
  if (f) ui_wake(500 - (int)(U.t % 500)); /* caret blink on a timer */
  int enter = f && U.kb_enter;
  return enter;
}

/* --------------------------------------------------------------- keyboard */

static const char *rows_l[] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
static const char *rows_s[] = {"1234567890", "@#$_&-+()/", "*\"',:;!?"};
static const char *rows_s2[] = {"~`|\\^=%[]{", "<>€£¥•§¶©", "}.,/:;!?"};

/* Big keys for a 4" screen: 4 rows of 72 px (keys 64 px tall, 44 px wide),
 * every finger tracked (two-thumb typing never drops a key), the key is chosen
 * where the finger lifts (slide to correct), gaps snap to the nearest key. */
#define KB_H 312
#define KB_PITCH 72
enum { KT_CH, KT_SHIFT, KT_DEL, KT_PAGE, KT_ALT, KT_SPACE, KT_ENTER, KT_EMO, KT_LANG, KT_TAB, KT_PREV, KT_NEXT };
typedef struct { rect_t r; char lab[12]; int t, arg; } kkey_t;

/* pages: 0 English, 1-2 numbers/symbols, 3 world symbols panel, 4 Arabic */
static int kb_lang;   /* letters page to return to: 0 English, 4 Arabic */
static const char *rows_ar[] = {"ضصثقفغعهخحج", "شسيبلاتنمكط", "ذئءؤرىةوزظد"};

/* world symbols, by category; characters no installed font can draw are hidden */
static const struct { const char *tab, *set; } SYMS[] = {
    {"\xe2\x98\xba", "😀 😁 😂 😃 😄 😅 😆 😉 😊 😋 😎 😍 😘 😗 😙 😚 😐 😑 😶 😏 😒 😓 😔 😕 😖 😞 😟 😤 😢 😭 😦 😧 😨 😩 😬 😰 😱 😳 😵 😡 😠 😷 😴 😇 😈 👍 👎 👌 ✌ ✋ 👊 👏 🙏 💪 👀 💋 ❤ 💔 💕 💖 💯 🔥 ⭐ 🌟 ✨ ⚡ ☀ ☁ ☂ ☃ ❄ 🌙 🌍 🌹 🌸 🍀 🍎 🍕 ☕ 🎂 🎉 🎁 🎵 🎶 ⚽ 🏆 🚀 ✈ 🚗 🏠 📱 💻 📷 🔒 🔑 💡 📌 ✅ ❌ ❓ ❗"},
    {"\xe2\x99\xa5", "♥ ♡ ★ ☆ ✓ ✔ ✗ ✘ ☑ ☒ ☐ ♠ ♣ ♦ ♤ ♧ ♢ ♪ ♫ ♩ ♬ ☎ ☏ ✉ ✂ ✎ ✏ ✒ ⌚ ⌛ ⏰ ⚠ ♻ ⚙ ⚖ ⚓ ☢ ☣ ☯ ☮ ✝ ☪ ✡ ☸ ♀ ♂ ⚤ ☠ ☤ ⚕ ♈ ♉ ♊ ♋ ♌ ♍ ♎ ♏ ♐ ♑ ♒ ♓ ☼ ☽ ☾ ✿ ❀ ❁ ✦ ✧ ✪ ✯ ✰ ❖ ❦ ❧"},
    {"\xe2\x86\x92", "← ↑ → ↓ ↔ ↕ ↖ ↗ ↘ ↙ ⇐ ⇑ ⇒ ⇓ ⇔ ⇕ ↩ ↪ ↺ ↻ ⟵ ⟶ ⟷ ⟸ ⟹ ⟺ ➔ ➜ ➝ ➞ ➟ ➠ ➡ ➢ ➣ ➤ ➥ ➦ ▲ ▼ ◀ ▶ △ ▽ ◁ ▷ ⬆ ⬇ ⬅ ↞ ↠ ↢ ↣ ↤ ↦ ↰ ↱ ↲ ↳ ⤴ ⤵"},
    {"\xe2\x88\x91", "± × ÷ ≠ ≈ ≡ ≤ ≥ ≪ ≫ ∞ √ ∛ ∜ ∑ ∏ ∫ ∬ ∮ ∂ ∆ ∇ ∈ ∉ ∋ ∩ ∪ ⊂ ⊃ ⊆ ⊇ ∀ ∃ ∄ ∅ ¬ ∧ ∨ ⊕ ⊗ ⊥ ∥ ∠ ∡ ° ′ ″ ‰ ‱ ∝ ∴ ∵ ∼ ≅ ≃ ¹ ² ³ ⁴ ⁵ ⁶ ⁷ ⁸ ⁹ ⁰ ⁿ ₀ ₁ ₂ ₃ ₄ ½ ⅓ ⅔ ¼ ¾ ⅛ π µ ℕ ℤ ℚ ℝ ℂ ℵ"},
    {"\xe2\x82\xac", "€ £ ¥ ¢ ₹ ₽ ₺ ₩ ₪ ₫ ₦ ₱ ₴ ₸ ₼ ₾ ₿ ¤ $ © ® ™ ℗ § ¶ † ‡ • ‣ … · « » ‹ › “ ” ‘ ’ „ ‚ – — ¡ ¿ ※ № ℃ ℉ ℓ ℮ ⁂ ⁎ ¦ ¨ ¯ ´ ¸ ˆ ˜"},
    {"\xce\xa9", "α β γ δ ε ζ η θ ι κ λ μ ν ξ ο π ρ σ ς τ υ φ χ ψ ω Α Β Γ Δ Ε Ζ Η Θ Ι Κ Λ Μ Ν Ξ Ο Π Ρ Σ Τ Υ Φ Χ Ψ Ω а б в г д е ж з и й к л м н о п р с т у ф х ц ч ш щ ъ ы ь э ю я"},
    {"\xc3\xa9", "à á â ä ã å ā æ ç ć č è é ê ë ē ę ğ ì í î ï ı ł ñ ń ò ó ô ö õ ø ō œ ř ś š ş ß ù ú û ü ū ý ÿ ž ź ż À Á Â Ä Ã Å Æ Ç È É Ê Ë Ì Í Î Ï Ñ Ò Ó Ô Ö Õ Ø Œ Š Ş Ù Ú Û Ü Ý Ž ð þ Ð Þ"},
    {"\xd8\xb9", "أ إ آ ٱ ـ َ ً ُ ٌ ِ ٍ ّ ْ ، ؛ ؟ ٠ ١ ٢ ٣ ٤ ٥ ٦ ٧ ٨ ٩ ٪ ﷺ ﷲ پ چ ژ گ ڤ ڭ ی ۰ ۱ ۲ ۳ ۴ ۵ ۶ ۷ ۸ ۹ ש ת א ב ג ד ה ו ז ח ט י כ ל מ נ ס ע פ צ ק ר"},
    {"\xe2\x96\xa0", "■ □ ▪ ▫ ▬ ▭ ▮ ▯ ● ○ ◎ ◉ ◌ ◆ ◇ ◈ ◊ ▲ △ ▼ ▽ ◢ ◣ ◤ ◥ ★ ☆ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼ ─ │ ═ ║ ╔ ╗ ╚ ╝ ╠ ╣ ╦ ╩ ╬ ╭ ╮ ╯ ╰ █ ▓ ▒ ░ ▀ ▄ ▌ ▐"},
};
#define NSYMCAT ((int)(sizeof SYMS / sizeof SYMS[0]))
static int sym_cat, sym_pg;
static char sym_cache[NSYMCAT + 1][760][8]; /* drawable symbols per category; [NSYMCAT] = recent */
static int sym_n[NSYMCAT + 1] = {0}, sym_ready[NSYMCAT];

static void sym_prepare(int c) {
  if (sym_ready[c]) return;
  sym_ready[c] = 1;
  const char *p = SYMS[c].set;
  while (*p && sym_n[c] < 760) {
    while (*p == ' ') p++;
    const char *e = p;
    while (*e && *e != ' ') e++;
    int L = (int)(e - p);
    if (L > 0 && L < 8) {
      const unsigned char *u = (const unsigned char *)p;
      int cp = u[0] < 0x80 ? u[0] : u[0] < 0xE0 ? (u[0] & 31) << 6 | (u[1] & 63)
             : u[0] < 0xF0 ? (u[0] & 15) << 12 | (u[1] & 63) << 6 | (u[2] & 63)
                           : (u[0] & 7) << 18 | (u[1] & 63) << 12 | (u[2] & 63) << 6 | (u[3] & 63);
      if (font_has(cp)) { memcpy(sym_cache[c][sym_n[c]], p, L); sym_cache[c][sym_n[c]][L] = 0; sym_n[c]++; }
    }
    p = e;
  }
  if (c == 0) /* emoji: the hand-picked ones first, then every other emoji the phone can draw */
    for (int i = 0; i < UDB_CAT[0].n && sym_n[0] < 760; i++) {
      uint32_t cp = UDB_CP[UDB_CAT[0].start + i];
      char u[8];
      u[0] = (char)(0xF0 | cp >> 18), u[1] = (char)(0x80 | (cp >> 12 & 63)), u[2] = (char)(0x80 | (cp >> 6 & 63)), u[3] = (char)(0x80 | (cp & 63)), u[4] = 0;
      if (cp < 0x10000) u[0] = (char)(0xE0 | cp >> 12), u[1] = (char)(0x80 | (cp >> 6 & 63)), u[2] = (char)(0x80 | (cp & 63)), u[3] = 0;
      int dup = 0;
      for (int k = 0; k < sym_n[0] && !dup; k++) dup = !strcmp(sym_cache[0][k], u);
      if (!dup) snprintf(sym_cache[0][sym_n[0]++], 8, "%s", u);
    }
}

void ui_kb_remember(const char *s);
static void sym_used(const char *s) { /* recent list, newest first */
  int R = NSYMCAT, n = sym_n[R];
  for (int i = 0; i < n; i++)
    if (!strcmp(sym_cache[R][i], s)) { memmove(sym_cache[R][1], sym_cache[R][0], 8 * i); snprintf(sym_cache[R][0], 8, "%s", s); return; }
  if (n < 24) n++;
  memmove(sym_cache[R][1], sym_cache[R][0], 8 * (n - 1));
  snprintf(sym_cache[R][0], 8, "%s", s);
  sym_n[R] = n;
}
void ui_kb_remember(const char *s) { sym_used(s); }
static kkey_t kk[48];
static int nk;
static uint64_t shift_t, del_rep_t;
static int del_finger = -1, del_repeated;

int ui_kb_height(void) { return (int)(ease_out(U.kb_anim) * KB_H); }
int ui_kb_target(void) { return U.focus ? KB_H : 0; }

static void kb_raw_put(const char *s, int n) {
  for (int i = 0; i < n && U.kb_nev < (int)sizeof U.kb_ev; i++) U.kb_ev[U.kb_nev++] = s[i];
  U.animating = 1; /* the terminal takes keys next frame: run it now, not at the next wake-up */
}

static void kb_put(const char *s) {
  if (U.kb_raw) { kb_raw_put(s, strlen(s)); return; }
  if (!U.kb_buf) return;
  size_t n = strlen(U.kb_buf);
  if (n + strlen(s) < (size_t)U.kb_cap - 1) strcat(U.kb_buf, s);
}

static void kb_back(void) {
  if (U.kb_raw) { kb_raw_put("\x7f", 1); return; }
  if (!U.kb_buf) return;
  size_t n = strlen(U.kb_buf);
  while (n > 0) {
    n--;
    if (((unsigned char)U.kb_buf[n] & 0xC0) != 0x80) break; /* utf-8 start byte */
  }
  U.kb_buf[n] = 0;
}

static void addk(int x, int y, int w, const char *lab, int t) {
  if (nk >= 48) return;
  kk[nk].r = (rect_t){x, y, w, KB_PITCH};
  snprintf(kk[nk].lab, sizeof kk[nk].lab, "%s", lab);
  kk[nk].t = t;
  kk[nk].arg = 0;
  nk++;
}

static void kb_layout_symbols(int y0) {
  int W = U.fb.w, kw = W / 10, top = y0 + 8;
  /* category tabs (recent first when there is one) */
  int ntab = NSYMCAT + (sym_n[NSYMCAT] > 0), tw = W / ntab, t0 = sym_n[NSYMCAT] > 0;
  if (sym_cat == NSYMCAT && !t0) sym_cat = 0;
  for (int i = 0; i < ntab; i++) {
    int c = t0 ? (i == 0 ? NSYMCAT : i - 1) : i;
    addk(i * tw, top, i == ntab - 1 ? W - i * tw : tw, c == NSYMCAT ? "\xe2\x86\xba" : SYMS[c].tab, KT_TAB);
    kk[nk - 1].r.h = 46;
    kk[nk - 1].arg = c;
  }
  if (sym_cat < NSYMCAT) sym_prepare(sym_cat);
  int per = 24, n = sym_n[sym_cat], pages = (n + per - 1) / per;
  if (pages < 1) pages = 1;
  if (sym_pg >= pages) sym_pg = pages - 1;
  if (sym_pg < 0) sym_pg = 0;
  int gy = top + 48, ch = (3 * KB_PITCH - 48) / 3, cw = W / 8;
  for (int k = 0; k < per; k++) {
    int i = sym_pg * per + k;
    if (i >= n) break;
    addk((k % 8) * cw, gy + (k / 8) * ch, cw, sym_cache[sym_cat][i], KT_CH);
    kk[nk - 1].r.h = ch;
    kk[nk - 1].arg = 1; /* a symbol: remembered in "recent" */
  }
  int y = y0 + 12 + 3 * KB_PITCH;
  addk(0, y, kw * 3 / 2, "abc", KT_PAGE);
  char pg[16];
  snprintf(pg, sizeof pg, "%d/%d", sym_pg + 1, pages);
  addk(kw * 3 / 2, y, kw * 3 / 2, "\xe2\x80\xb9", KT_PREV);
  addk(kw * 3, y, kw * 3, " ", KT_SPACE);
  addk(kw * 6, y, kw, pg, KT_ALT);
  addk(kw * 7, y, kw * 3 / 2, "\xe2\x80\xba", KT_NEXT);
  addk(kw * 17 / 2, y, W - kw * 17 / 2, "", KT_DEL);
}

static void kb_layout(int y0) {
  nk = 0;
  if (U.kb_page == 3) { kb_layout_symbols(y0); return; }
  int W = U.fb.w, kw = W / 10, top = y0 + 12;
  const char **rows = U.kb_page == 0 ? rows_l : U.kb_page == 1 ? rows_s : U.kb_page == 2 ? rows_s2 : rows_ar;
  int arabic = U.kb_page == 4;
  nk = 0;
  for (int rI = 0; rI < 3; rI++) {
    const char *p = rows[rI];
    int n = 0;
    for (const char *q = p; *q;) { n++; q += ((*q & 0xE0) == 0xC0) ? 2 : ((*q & 0xF0) == 0xE0) ? 3 : 1; }
    int y = top + rI * KB_PITCH, w = arabic ? W / n : kw, x = (W - n * w) / 2;
    if (rI == 2 && !arabic) { w = (W - 2 * (kw * 3 / 2)) / n; x = kw * 3 / 2 + (W - 2 * (kw * 3 / 2) - n * w) / 2; }
    for (int i = 0; i < n; i++) {
      char k[8] = {0};
      int cl = ((*p & 0xE0) == 0xC0) ? 2 : ((*p & 0xF0) == 0xE0) ? 3 : 1;
      memcpy(k, p, cl);
      p += cl;
      if (U.kb_page == 0 && U.kb_shift && k[0] >= 'a' && k[0] <= 'z') k[0] -= 32;
      /* the outer keys of an indented row reach the edge: easier to hit */
      int xx = x + i * w, ww = w;
      if (i == 0 && (rI == 1 || arabic)) { ww += xx; xx = 0; }
      if (i == n - 1 && (rI == 1 || arabic)) ww = W - xx;
      addk(xx, y, ww, k, KT_CH);
    }
    if (rI == 2 && !arabic) {
      addk(0, y, x, U.kb_page ? (U.kb_page == 1 ? "1/2" : "2/2") : "", U.kb_page ? KT_ALT : KT_SHIFT);
      addk(x + n * w, y, W - x - n * w, "", KT_DEL);
    }
  }
  int y = top + 3 * KB_PITCH;
  int letters = U.kb_page == 0 || arabic;
  addk(0, y, kw * 3 / 2, letters ? "?123" : (kb_lang ? "\xd8\xa3\xd8\xa8\xd8\xaa" : "abc"), KT_PAGE);
  addk(kw * 3 / 2, y, kw, "\xe2\x98\xba", KT_EMO);
  addk(kw * 5 / 2, y, kw, arabic ? "EN" : "\xd8\xb9", KT_LANG);
  addk(kw * 7 / 2, y, kw * 7 / 2, " ", KT_SPACE);
  if (arabic) addk(kw * 7, y, kw * 3 / 2, "", KT_DEL);
  else addk(kw * 7, y, kw * 3 / 2, ".", KT_CH);
  addk(kw * 17 / 2, y, W - kw * 17 / 2, "", KT_ENTER);
}

/* key under a point; gaps and near misses snap to the closest key */
static int kb_find(int x, int y) {
  int best = -1, bd = 1 << 30;
  for (int i = 0; i < nk; i++) {
    rect_t r = kk[i].r;
    int dx = x < r.x ? r.x - x : x >= r.x + r.w ? x - (r.x + r.w - 1) : 0;
    int dy = y < r.y ? r.y - y : y >= r.y + r.h ? y - (r.y + r.h - 1) : 0;
    int d = dx * dx + dy * dy * 2;
    if (d < bd) { bd = d; best = i; }
  }
  return bd <= 30 * 30 ? best : -1;
}

static void kb_fire(int i) {
  kkey_t *k = &kk[i];
  hap(k->t == KT_ENTER ? HAP_TAP : HAP_TICK); /* a firmer tap on Enter, a light tick on the rest */
  switch (k->t) {
    case KT_CH:
      kb_put(k->lab);
      if (k->arg) sym_used(k->lab);
      if (U.kb_shift == 1) U.kb_shift = 0;
      break;
    case KT_EMO: U.kb_page = 3; sym_pg = 0; break;
    case KT_LANG: kb_lang = kb_lang ? 0 : 4; U.kb_page = kb_lang; break;
    case KT_TAB: sym_cat = k->arg; sym_pg = 0; break;
    case KT_PREV: sym_pg--; if (sym_pg < 0) sym_pg = 1 << 20; break; /* wraps to the last page */
    case KT_NEXT: sym_pg++; if (sym_pg * 24 >= sym_n[sym_cat]) sym_pg = 0; break;
    case KT_SPACE: kb_put(" "); break;
    case KT_DEL: kb_back(); break;
    case KT_SHIFT:
      if (U.kb_shift == 0) { U.kb_shift = U.t - shift_t < 400 ? 2 : 1; }
      else U.kb_shift = (U.kb_shift == 1 && U.t - shift_t < 400) ? 2 : 0;
      shift_t = U.t;
      break;
    case KT_ALT: if (U.kb_page != 3) U.kb_page = U.kb_page == 1 ? 2 : 1; break;
    case KT_PAGE: U.kb_page = (U.kb_page == 0 || U.kb_page == 4) ? 1 : kb_lang; break;
    case KT_ENTER:
      if (U.kb_raw) kb_raw_put("\r", 1);
      else kb_enter_next = 1;
      break;
  }
  U.animating = 1;
}

static void kb_paint(int i, int held) {
  kkey_t *k = &kk[i];
  rect_t r = k->r;
  int x = r.x + 3, y = r.y + 4, w = r.w - 6, h = r.h - 8;
  int special = k->t != KT_CH && k->t != KT_SPACE;
  uint32_t top, bot, ink = C_TEXT;
  if (k->t == KT_ENTER) { top = rgb(92, 172, 255); bot = rgb(36, 112, 230); ink = rgb(4, 14, 30); }
  else if (k->t == KT_SHIFT && U.kb_shift) { top = rgb(50, 64, 92); bot = rgb(42, 54, 78); ink = C_ACC; }
  else if (k->t == KT_TAB && k->arg == sym_cat) { top = bot = C_ACC; ink = rgb(4, 14, 30); }
  else if (k->t == KT_TAB) { top = rgb(24, 29, 38); bot = rgb(20, 24, 32); ink = rgb(196, 206, 222); }
  else if (k->arg && k->t == KT_CH) { top = rgb(38, 46, 60); bot = rgb(32, 39, 52); }
  else if (special) { top = rgb(28, 34, 45); bot = rgb(23, 28, 38); ink = rgb(196, 206, 222); }
  else { top = rgb(46, 56, 72); bot = rgb(36, 44, 58); }
  if (held) { top = mix(top, rgb(255, 255, 255), 60); bot = mix(bot, rgb(255, 255, 255), 40); }
  rrect(&U.fb, x, y + 2, w, h, 9, rgb(0, 0, 0), 110); /* key shadow */
  rrect_vg(&U.fb, x, y, w, h, 9, top, bot, 255);
  int cx = x + w / 2, cy = y + h / 2;
  if (k->t == KT_SHIFT) {
    icon_draw(&U.fb, IC_SHIFT, cx, cy, 26, ink, 255);
    if (U.kb_shift == 2) rect(&U.fb, cx - 9, cy + 15, 18, 2, ink);
  } else if (k->t == KT_DEL) icon_draw(&U.fb, IC_DEL, cx, cy, 28, ink, 255);
  else if (k->t == KT_ENTER) icon_draw(&U.fb, IC_ENTER, cx, cy, 28, ink, 255);
  else if (k->t == KT_SPACE) rrect(&U.fb, cx - 30, cy + 8, 60, 3, 1, rgb(140, 136, 160), 255);
  else {
    if (k->arg && k->t == KT_CH && sym_cat == 0) ink = rgb(255, 214, 102); /* emoji: warm gold */
    int px = k->t == KT_TAB ? 22 : k->t == KT_PREV || k->t == KT_NEXT ? 30 : special ? 17
             : k->arg ? 27 : (strlen(k->lab) == 1 ? 25 : 24);
    int tw = text_width(F_UI, px, k->lab);
    text(&U.fb, F_UI, px, cx - tw / 2, cy - px / 2 - 3, k->lab, ink, 255);
  }
}

static void kb_bubble(int i) {
  kkey_t *k = &kk[i];
  if (k->t != KT_CH) return;
  int w = k->r.w + 22 < 62 ? 62 : k->r.w + 22, h = 74;
  int x = k->r.x + k->r.w / 2 - w / 2, y = k->r.y - h + 6;
  if (x < 2) x = 2;
  if (x + w > U.fb.w - 2) x = U.fb.w - 2 - w;
  rrect(&U.fb, x, y + 3, w, h, 14, rgb(0, 0, 0), 120);
  rrect_vg(&U.fb, x, y, w, h, 14, rgb(80, 96, 124), rgb(56, 68, 90), 255);
  int tw = text_width(F_UI, 38, k->lab);
  text(&U.fb, F_UI, 38, x + (w - tw) / 2, y + 12, k->lab, C_TEXT, 255);
}

static void keyboard(void) {
  U.kb_visible = U.focus != 0;
  U.kb_anim = ui_anim(0xBEEF, U.kb_visible ? 1 : 0, 16);
  if (U.kb_anim < 0.01f) { U.kb_shift = U.kb_shift == 2 ? 2 : 0; return; }
  int H = ui_kb_height(), y0 = U.fb.h - H, W = U.fb.w;
  clip_reset(&U.fb);
  vgrad(&U.fb, y0, U.fb.h, rgb(18, 22, 30), rgb(10, 9, 16));
  rect(&U.fb, 0, y0, W, 1, C_LINE);
  kb_layout(y0);
  /* keys answer before the slide fully settles, but only to fingers that
   * landed after that: the tap that focused a field never types a letter */
  static uint64_t live_since;
  int live = U.kb_anim > 0.85f;
  if (!live) live_since = 0;
  else if (!live_since) live_since = now_ms();
  /* fingers that lifted this frame type the key where they lifted; a key that
   * changes the layer (shift, 123, language) is drawn changed in this same frame:
   * painting first showed the old layer one more frame, a visible flick */
  int page0 = U.kb_page, shift0 = U.kb_shift, sym0 = sym_pg, cat0 = sym_cat;
  for (int t = 0; t < U.ntap; t++) {
    if (!live || U.tap[t].sy < y0 || U.tap[t].t0 < live_since) continue;
    int i = kb_find(U.tap[t].x, U.tap[t].y);
    if (i < 0) continue;
    if (kk[i].t == KT_DEL && del_repeated) { del_repeated = 0; continue; }
    kb_fire(i);
  }
  if (U.kb_page != page0 || U.kb_shift != shift0 || sym_pg != sym0 || sym_cat != cat0) kb_layout(y0);
  /* which keys are under a finger right now */
  int held[48] = {0};
  int bubble = -1;
  for (int f = 0; f < 5; f++) {
    if (!U.fdown[f] || U.fsy[f] < y0 || !live || U.ft0[f] < live_since) continue;
    int i = kb_find(U.fx[f], U.fy[f]);
    if (i < 0) continue;
    held[i] = 1;
    bubble = i;
    /* hold delete: repeats, accelerating */
    if (kk[i].t == KT_DEL) {
      uint64_t age = U.t - U.ft0[f];
      if (del_finger != f) { del_finger = f; del_repeated = 0; del_rep_t = U.t; }
      if (age > 420 && U.t - del_rep_t >= (age > 1500 ? 40u : 85u)) { kb_back(); del_rep_t = U.t; del_repeated = 1; }
      U.animating = 1;
    }
  }
  for (int i = 0; i < nk; i++) kb_paint(i, held[i]);
  if (bubble >= 0) kb_bubble(bubble);
  int any_del = 0;
  for (int f = 0; f < 5; f++) if (U.fdown[f] && f == del_finger) any_del = 1;
  if (!any_del) del_finger = -1;
  if (bubble >= 0) U.animating = 1;
}

/* ------------------------------------------------------------------ toast */

static char toast_msg[160];
static uint64_t toast_t;

void ui_toast(const char *msg) {
  snprintf(toast_msg, sizeof toast_msg, "%s", msg);
  toast_t = now_ms();
}

void ui_toast_draw(void) {
  if (!toast_msg[0]) return;
  float age = (U.t - toast_t) / 1000.0f;
  if (age > 2.6f) { toast_msg[0] = 0; return; }
  float a = age < 0.2f ? age / 0.2f : age > 2.2f ? (2.6f - age) / 0.4f : 1;
  U.animating = 1;
  clip_reset(&U.fb);
  int tw = text_width(F_UI, 20, toast_msg);
  int w = tw + 36, x = (U.fb.w - w) / 2, y = U.fb.h - ui_kb_height() - 90 + (int)((1 - ease_out(a)) * 20);
  rrect(&U.fb, x, y, w, 44, 22, rgb(36, 44, 54), (int)(a * 245));
  text(&U.fb, F_UI, 20, x + 18, y + 11, toast_msg, C_TEXT, (int)(a * 255));
}

int ui_drag(unsigned id, rect_t hit, int axis, int grab) {
  if (U.pressed && ui_hit(hit) && !U.scroll_owner) {
    U.active = id;
    if (grab) U.scroll_owner = id;
  }
  if (U.active != id) return 0;
  if (U.released) return U.scroll_owner == id ? 1 : !U.moved ? 2 : 0;
  if (!U.down) return 0;
  if (U.scroll_owner && U.scroll_owner != id) { U.active = 0; return 0; } /* the page took it */
  if (U.scroll_owner == id) return 1;
  if (U.moved) {
    int dx = abs(U.px - U.sx), dy = abs(U.py - U.sy);
    if (axis ? dy > dx : dx > dy) { U.scroll_owner = id; return 1; }
    U.active = 0; /* wrong direction: leave it to the page */
  }
  return 0;
}

void ui_end(void) {
  /* tapping outside a field/keyboard closes the keyboard */
  if (U.pressed && U.focus && !over_kb() && U.active == 0) {
    /* field handled its own press; if no field claimed it this frame, drop focus */
  }
  /* the keyboard keeps its physical layout in every language */
  ui_rtl(0);
  keyboard();
  ui_rtl(ui_lang == LANG_AR);
  ui_toast_draw();
  ui_rtl(0); /* input and screenshots work in screen coordinates */
  if (U.released) { U.active = 0; U.scroll_owner = 0; }
  U.pressed = U.released = 0;
  U.ntap = 0;
  U.key = K_NONE;
  if (access("/tmp/alm/shot", F_OK) == 0) { /* remote screenshot: touch /tmp/alm/shot */
    unlink("/tmp/alm/shot");
    FILE *o = fopen("/tmp/alm/fb.raw", "wb");
    if (o) { fwrite(U.fb.back, 4, (size_t)U.fb.w * U.fb.h, o); fclose(o); }
  }
  /* remote video: mkdir /tmp/alm/rec -> every frame lands there at half size
   * (240x400, with a timestamp) until 240 frames or the folder goes away */
  static int rec_n = -1;
  static uint64_t rec_check;
  if (U.t - rec_check > 500 || rec_n >= 0) {
    rec_check = U.t;
    if (access("/tmp/alm/rec", F_OK) == 0) {
      if (rec_n < 0) rec_n = 0;
      if (rec_n < 240) {
        char pth[64];
        snprintf(pth, sizeof pth, "/tmp/alm/rec/%04d-%llu.raw", rec_n++, (unsigned long long)U.t);
        FILE *o = fopen(pth, "wb");
        if (o) {
          static uint32_t half[240 * 400];
          for (int y = 0; y < 400 && y * 2 < U.fb.h; y++)
            for (int x = 0; x < 240 && x * 2 < U.fb.w; x++) half[y * 240 + x] = U.fb.back[(size_t)(y * 2) * U.fb.w + x * 2];
          fwrite(half, 4, 240 * 400, o);
          fclose(o);
        }
      }
    } else rec_n = -1;
  }
  uint64_t t1 = now_ms();
  fb_present(&U.fb);
  if (trace_on) {
    uint64_t t2 = now_ms();
    extern uint32_t prof_text, prof_rrect, prof_other;
    fprintf(stderr, "prof text=%u rrect=%u grad=%u\n", prof_text, prof_rrect, prof_other);
    prof_text = prof_rrect = prof_other = 0;
    fprintf(stderr, "frame draw=%llu present=%llu gap=%llu down=%d y=%d\n", (unsigned long long)(t1 - U.t),
            (unsigned long long)(t2 - t1), (unsigned long long)(U.t - last_frame_end), U.down, U.py);
    last_frame_end = t2;
  }
}

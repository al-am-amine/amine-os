/* Lock screen: PIN, password or pattern. The secret never touches disk:
 * /data/alm/lock.conf holds
 *   ALML2 <type> <blocks> <passes> <salt hex 32> <argon2i hash hex 64>
 * (type 0 PIN, 1 password, 2 pattern, 3 knock; hashed as "<type>:<secret>").
 * Knock: taps on the four quarters of a ring, with the rhythm; the secret is
 * the quarters 1-4 with "-" wherever the pause was long (relative to that
 * entry's own pace, so playing it faster or slower still matches).
 * The older "ALML1 <blocks> <passes> <salt> <hash>" (bare PIN) still opens.
 * Failed attempts are persisted (lock.fail) and cost an exponential wait,
 * so rebooting does not reset the counter. */
#include "lock.h"
#include "haptics.h"
#include "rand.h"
#include "sd.h"

#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <pthread.h>
#include <unistd.h>

#include "../third_party/monocypher/monocypher.h"
#include "apps.h"
#include "logo.h"
#include "guard.h"
#include "icons.h"
#include "settings.h"
#include "ui.h"
#include "i18n.h"

#define CONF "/data/alm/lock.conf"
#define FAILF "/data/alm/lock.fail"
#define BLOCKS 8192 /* 8 MiB per guess */
#define PASSES 2
#define MAXLEN 64

enum { L_OPEN, L_ENTER, L_NEW1, L_NEW2, L_OLD };
static int mode = L_OPEN, busy, shake_t0_set, changing;
static int cur_type, new_type; /* LOCK_PIN / LOCK_PASSWORD / LOCK_PATTERN */
static int pat[9], npat;       /* pattern being drawn: dot indices */
static char code[MAXLEN + 1], first[MAXLEN + 1];
static char msg[64];
static float leave = 0; /* 0 = covering, 1 = gone (slide-up animation) */
static int leaving;
static void (*wipe_cb)(void); /* pending factory reset, run after the current code */
static int relock;             /* screen went off while a change was being checked */
static uint64_t shake_t0;
static fb_t bg;
/* clock face shown first; touching or swiping it brings up the unlock method */
static int face = 1;
static float fv = 1; /* 1 = face, 0 = unlock method */
/* knock entry */
static int nk;
static uint64_t ktime[MAXLEN];
static char kq[MAXLEN];
static uint64_t kflash;

static void hex(char *out, const uint8_t *b, int n) {
  for (int i = 0; i < n; i++) sprintf(out + i * 2, "%02x", b[i]);
}
static int unhex(uint8_t *b, const char *s, int n) {
  for (int i = 0; i < n; i++) {
    unsigned v;
    if (sscanf(s + i * 2, "%2x", &v) != 1) return -1;
    b[i] = v;
  }
  return 0;
}

/* 0, or -1 when the 8 MiB of Argon2 work memory is not there (the check did not run) */
static int kdf(uint8_t out[32], const char *pin, const uint8_t salt[16], uint32_t blocks, uint32_t passes) {
  void *work = malloc((size_t)blocks * 1024);
  if (!work) return -1;
  crypto_argon2_config cfg = {CRYPTO_ARGON2_I, blocks, passes, 1};
  crypto_argon2_inputs in = {(const uint8_t *)pin, salt, (uint32_t)strlen(pin), 16};
  crypto_argon2(out, 32, work, cfg, in, crypto_argon2_no_extras);
  crypto_wipe(work, (size_t)blocks * 1024);
  free(work);
  return 0;
}

int lock_has_code(void) { return access(CONF, F_OK) == 0; }

static void tagged(char *out, int cap, int type, const char *secret) { snprintf(out, cap, "%d:%s", type, secret); }

static int store(const char *pin) {
  uint8_t salt[16], h[32];
  char in[MAXLEN + 8];
  tagged(in, sizeof in, new_type, pin);
  int bad = alm_random(salt, 16) || kdf(h, in, salt, BLOCKS, PASSES);
  crypto_wipe(in, sizeof in);
  if (bad) { crypto_wipe(h, 32); return -1; } /* never a code under a predictable salt */
  char sh[33], hh[65];
  hex(sh, salt, 16);
  hex(hh, h, 32);
  crypto_wipe(h, 32);
  FILE *f = fopen(CONF ".tmp", "w");
  if (!f) return -1;
  fprintf(f, "ALML2 %d %d %d %s %s\n", new_type, BLOCKS, PASSES, sh, hh);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  chmod(CONF ".tmp", 0600);
  if (rename(CONF ".tmp", CONF)) return -1;
  cur_type = new_type;
  return 0;
}

/* reads the header; returns 0 on success */
static int read_conf(int *type, unsigned *blocks, unsigned *passes, char *sh, char *hh, int *v2) {
  FILE *f = fopen(CONF, "r");
  if (!f) return -1;
  char tag[8];
  int ok = 0;
  *type = 0;
  if (fscanf(f, "%7s", tag) == 1) {
    if (!strcmp(tag, "ALML2")) { *v2 = 1; ok = fscanf(f, "%d %u %u %39s %79s", type, blocks, passes, sh, hh) == 5; }
    else if (!strcmp(tag, "ALML1")) { *v2 = 0; ok = fscanf(f, "%u %u %39s %79s", blocks, passes, sh, hh) == 4; }
  }
  fclose(f);
  return ok && *type >= 0 && *type <= 3 ? 0 : -1;
}

/* 1 the owner's code, 0 not, -2 the check could not run (no memory) */
static int verify(const char *pin) {
  if (!lock_has_code()) return 1;
  char sh[40], hh[80], in[MAXLEN + 8];
  unsigned blocks, passes;
  int type, v2;
  uint8_t salt[16], want[32], got[32];
  if (read_conf(&type, &blocks, &passes, sh, hh, &v2) || blocks < 8 || blocks > 65536 || passes < 1 || passes > 8 ||
      unhex(salt, sh, 16) || unhex(want, hh, 32))
    return 0;
  if (v2) tagged(in, sizeof in, type, pin);
  else snprintf(in, sizeof in, "%s", pin);
  int ran = kdf(got, in, salt, blocks, passes) == 0;
  crypto_wipe(in, sizeof in);
  if (!ran) return -2;
  int good = crypto_verify32(got, want) == 0;
  crypto_wipe(got, 32);
  return good;
}

/* ------------------------------------------------------------ throttle */

static void fails(int *n, long long *t) {
  *n = 0;
  *t = 0;
  FILE *f = fopen(FAILF, "r");
  if (f) { fscanf(f, "%d %lld", n, t); fclose(f); }
}
/* on disk before the answer is known: cutting the power after seeing "wrong" must not undo the count */
static void fails_set(int n) {
  if (!n) { unlink(FAILF); return; }
  int f = open(FAILF ".tmp", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (f < 0) return;
  char b[48];
  int k = snprintf(b, sizeof b, "%d %lld\n", n, (long long)time(0));
  int ok = write(f, b, k) == k && fsync(f) == 0;
  close(f);
  if (ok) rename(FAILF ".tmp", FAILF);
}
static int wait_left(void) {
  int n;
  long long t;
  fails(&n, &t);
  if (n < 5) return 0;
  long long w = 30LL << (n - 5 > 9 ? 9 : n - 5); /* 30 s, 1 min, 2 min ... ~4 h */
  long long left = t + w - time(0);
  return left > 0 ? (int)left : 0;
}

/* --------------------------------------------------------------- public */

int lock_type(void) { return cur_type; }

static void load_type(void) {
  char sh[40], hh[80];
  unsigned b, p;
  int t, v2;
  cur_type = read_conf(&t, &b, &p, sh, hh, &v2) == 0 ? t : LOCK_PIN;
}

void lock_init(void) {
  load_type();
  new_type = cur_type;
  mode = lock_has_code() ? L_ENTER : L_NEW1;
  face = mode == L_ENTER;
  fv = face;
  leave = 0;
  leaving = 0;
  code[0] = 0;
  msg[0] = 0;
}

int lock_active(void) { return mode != L_OPEN; }
int lock_sliding(void) { return leaving; }

void lock_reset(void) { unlink(CONF); unlink(FAILF); } /* factory reset: forget the screen code */

void lock_now(void) {
  /* a change/erase waiting for the current code is dropped back to a full lock:
   * otherwise screen-off then Back would return to the open phone */
  if (changing && busy && !leaving) { relock = 1; return; } /* applied once the check ends */
  if (mode != L_OPEN && !leaving && !changing) return;
  if (!lock_has_code()) return;
  changing = 0;
  wipe_cb = 0;
  crypto_wipe(first, sizeof first);
  npat = 0;
  mode = L_ENTER;
  leaving = 0;
  leave = 0;
  face = 1;
  fv = 1;
  nk = 0;
  crypto_wipe(code, sizeof code);
  msg[0] = 0;
  U.focus = 0;
}

/* destructive actions (factory reset) run only after the current code is
 * proven: same L_OLD step, same back-off; BACK cancels and nothing is erased */
void lock_request_wipe(void (*done)(void)) {
  if (!lock_has_code()) { done(); return; }
  lock_request_change(cur_type);
  wipe_cb = done;
}

void lock_request_change(int type) {
  wipe_cb = 0;
  load_type();
  new_type = type;
  npat = 0;
  changing = 1;
  face = 0;
  fv = 0;
  nk = 0;
  mode = lock_has_code() ? L_OLD : L_NEW1;
  leaving = 0;
  leave = 0;
  code[0] = 0;
  msg[0] = 0;
}

static void shake(const char *m) {
  snprintf(msg, sizeof msg, "%s", m);
  hap(HAP_ERROR);
  shake_t0 = U.t;
  shake_t0_set = 1;
  crypto_wipe(code, sizeof code);
  nk = 0;
}

static int trap_sprung;
int lock_trap_sprung(void) { int r = trap_sprung; trap_sprung = 0; return r; }

/* looks exactly like a successful unlock; the shell then shows the decoy */
static void spring_trap(void) {
  int n;
  long long t;
  fails(&n, &t);
  char ev[64];
  snprintf(ev, sizeof ev, "wrong unlock code (%d tries)", n);
  guard_event(ev);
  crypto_wipe(code, sizeof code);
  npat = 0;
  msg[0] = 0;
  trap_sprung = 1;
  decoy_start(); /* drawn under the sliding lock, like the real home would be */
  leaving = 1;
}

/* The Argon2 work (verify / store) runs on this thread so the screen keeps
 * animating; it used to freeze the frame for the whole check. */
static pthread_t kdf_th;
static volatile int kdf_done;
static int kdf_res;
static void *kdf_job(void *a) {
  (void)a;
  int r = 0;
  if (mode == L_ENTER || mode == L_OLD) {
    /* back-off is always enforced: never run verify() during the wait window,
     * even with the guard on, so the correct code cannot be confirmed then.
     * With the guard, a pending wait shows the decoy (r=0) instead of a timer. */
    if (wait_left()) r = (S.guard && mode == L_ENTER) ? 0 : -1;
    else {
      int n;
      long long t;
      fails(&n, &t);
      fails_set(n + 1); /* counted first, cleared below if it was the owner */
      r = verify(code);
      if (r == 1) fails_set(0);
      else if (r == -2) fails_set(n); /* not a guess: the check did not run */
    }
    if (r == 1 && lock_has_code()) { /* the owner: the SD card may open now (its own thread) */
      char in[MAXLEN + 8];
      tagged(in, sizeof in, cur_type, code);
      sd_on_unlock(in);
      crypto_wipe(in, sizeof in);
    }
  } else if (mode == L_NEW2 && !strcmp(code, first)) {
    r = store(code);
    if (r == 0) { /* re-seal the card's key under the new code */
      char in[MAXLEN + 8];
      tagged(in, sizeof in, new_type, code);
      sd_on_new_code(in);
      crypto_wipe(in, sizeof in);
    }
  }
  kdf_res = r;
  __sync_synchronize();
  kdf_done = 1;
  return 0;
}

static void submit(int kres) {
  if (mode == L_ENTER || mode == L_OLD) {
    /* intruder trap: once the guard threshold is reached, a wrong code (or any
     * code while the brute-force wait runs) "unlocks" into the decoy */
    /* with the trap on, the owner's code always works and every wrong code past
     * the threshold lands in the decoy (each try costs a screen-off cycle plus
     * the Argon2 check, so guessing stays hopeless); without it, the classic
     * exponential wait applies */
    if (kres == -2) { shake("Not enough memory - try again"); return; }
    if (kres < 0) return; /* still in the brute-force wait */
    if (kres) {
      fails_set(0);
      hap(HAP_CONFIRM);
      crypto_wipe(code, sizeof code);
      if (mode == L_OLD && wipe_cb) {
        void (*f)(void) = wipe_cb;
        wipe_cb = 0;
        changing = 0;
        mode = L_OPEN;
        npat = 0;
        msg[0] = 0;
        f(); /* erases, then lock_init() brings up set-new-code */
        return;
      }
      if (mode == L_OLD) { mode = L_NEW1; npat = 0; msg[0] = 0; return; }
      leaving = 1; /* slide away */
      changing = 0;
      msg[0] = 0;
    } else {
      int n; /* this try is already counted (kdf_job) */
      long long t;
      fails(&n, &t);
      if (mode == L_ENTER && S.guard && n >= S.guard_tries) { spring_trap(); return; }
      shake(n >= 5 ? "Too many tries - locked for a while" : cur_type == LOCK_PATTERN ? "Wrong pattern" : cur_type == LOCK_PASSWORD ? "Wrong password" : cur_type == LOCK_KNOCK ? "Wrong knock" : "Wrong PIN");
    }
  } else if (mode == L_NEW1) {
    int n = strlen(code);
    if (new_type == LOCK_PATTERN && n < 4) { shake("Connect at least 4 dots"); return; }
    if (new_type == LOCK_KNOCK) {
      int taps = 0;
      for (int i = 0; i < n; i++) taps += code[i] != '-';
      if (taps < 6) { shake("Knock at least 6 times"); return; }
    } else if (new_type != LOCK_PATTERN && n < 6) { shake(new_type == LOCK_PIN ? "Use at least 6 digits" : "Use at least 6 characters"); return; }
    snprintf(first, sizeof first, "%s", code);
    crypto_wipe(code, sizeof code);
    mode = L_NEW2;
    npat = 0;
    msg[0] = 0;
  } else if (mode == L_NEW2) {
    if (strcmp(code, first)) {
      crypto_wipe(first, sizeof first);
      mode = L_NEW1;
      shake(new_type == LOCK_PATTERN ? "Patterns differ - start again" : new_type == LOCK_KNOCK ? "Knocks differ - start again" : "Codes differ - start again");
      return;
    }
    int r = kres;
    crypto_wipe(first, sizeof first);
    crypto_wipe(code, sizeof code);
    if (r) { shake("Could not save passcode"); return; }
    leaving = 1;
    changing = 0;
    ui_toast("Passcode set");
  }
}

static void paint_bg(void) {
  surf_init(&bg, U.fb.w, U.fb.h);
  for (int y = 0; y < bg.h; y++) {
    for (int x = 0; x < bg.w; x++) {
      float fx = (float)x / bg.w, fy = (float)y / bg.h;
      float o = expf(-((fx - 0.15f) * (fx - 0.15f) + (fy - 0.0f) * (fy - 0.0f)) * 7) * 0.22f;  /* blue, top left */
      float p = expf(-((fx - 0.95f) * (fx - 0.95f) + (fy - 0.6f) * (fy - 0.6f)) * 6) * 0.18f;   /* indigo, right */
      float b = expf(-((fx - 0.25f) * (fx - 0.25f) + (fy - 1.0f) * (fy - 1.0f)) * 7) * 0.20f;  /* cyan, bottom */
      float d = (((x ^ y) & 3) - 1.5f) * 0.5f;
      int R = (int)(8 + 64 * o + 112 * p + 56 * b + d), G = (int)(10 + 156 * o + 122 * p + 204 * b + d),
          B = (int)(14 + 255 * o + 255 * p + 232 * b + d);
      bg.back[(size_t)y * bg.w + x] = rgb(R > 255 ? 255 : R, G > 255 ? 255 : G, B > 255 ? 255 : B);
    }
  }
  logo_draw(&bg, bg.w / 2, bg.h - 34, 18, 1, 0.7f);
}

static unsigned key_lp;     /* set to the id of a key held long enough this frame */
static uint64_t keyhold_t0;
static int keyhold_done;
static int key(int i, int cx, int cy, const char *label, const char *sub) {
  int r = 38;
  rect_t hit = {cx - r - 6, cy - r - 4, 2 * r + 12, 2 * r + 8};
  unsigned id = ui_id("lock-key", i);
  int inside = ui_hit(hit), clicked = 0, lpkey = i == 10; /* only delete acts on a long hold */
  if (U.pressed && inside) { U.active = id; keyhold_t0 = U.t; keyhold_done = 0; }
  int held = U.active == id && U.down;
  if (lpkey && held && inside && !keyhold_done && U.t - keyhold_t0 >= 500) { keyhold_done = 1; key_lp = id; hap(HAP_LONG); }
  if (lpkey && held && !keyhold_done) U.animating = 1;
  if (U.released && U.active == id) { clicked = inside && !(lpkey && keyhold_done); U.active = 0; }
  if (clicked) hap(HAP_TICK);
  float hv = ui_anim(id, held ? 1 : 0, held ? 50 : 8);
  circle(&U.fb, cx, cy, r, mix(rgb(255, 255, 255), C_ACC, (int)(hv * 255)), 16 + (int)(hv * 120));
  circle(&U.fb, cx, cy, r - 1, C_BG, 120 - (int)(hv * 60));
  /* delete and confirm are drawn as icons: a bare "<" and "OK" read as placeholders */
  int ic = !strcmp(label, "<") ? IC_DEL : !strcmp(label, "OK") ? IC_CHECK : 0;
  if (ic) icon_draw(&U.fb, ic, cx, cy, 28, ic == IC_CHECK ? C_ACC : C_TEXT, 255);
  else {
    int lw = text_width(F_LIGHT, 30, label);
    text(&U.fb, F_LIGHT, 30, cx - lw / 2, cy - (sub ? 24 : 18), label, C_TEXT, 255);
  }
  if (sub) {
    int sw = text_width(F_UI, 13, sub);
    text(&U.fb, F_UI, 13, cx - sw / 2, cy + 12, sub, C_MUTED, 255);
  }
  return clicked;
}

/* turns the taps into the secret: quarter digits, "-" before a long pause */
static void knock_encode(void) {
  int o = 0;
  uint64_t g[MAXLEN], med = 0;
  for (int i = 1; i < nk; i++) g[i] = ktime[i] - ktime[i - 1];
  if (nk > 2) { /* median gap = this entry's pace */
    uint64_t s[MAXLEN];
    for (int i = 1; i < nk; i++) s[i - 1] = g[i];
    for (int i = 0; i < nk - 1; i++)
      for (int j = i + 1; j < nk - 1; j++)
        if (s[j] < s[i]) { uint64_t t = s[i]; s[i] = s[j]; s[j] = t; }
    med = s[(nk - 2) / 2];
  }
  for (int i = 0; i < nk && o < MAXLEN - 1; i++) {
    if (i && med && g[i] * 10 > med * 17 && g[i] > 300 && o < MAXLEN - 2) code[o++] = '-';
    code[o++] = kq[i];
  }
  code[o] = 0;
  crypto_wipe(ktime, sizeof ktime);
  crypto_wipe(kq, sizeof kq);
  nk = 0;
}

/* the knock ring: four quarters, the whole ring pulses on each tap (which
 * quarter was hit is not shown), dots below play back the rhythm */
static void knock_draw(int can, float sx) {
  int cx = U.fb.w / 2 + (int)sx, cy = 470, R = 150;
  float k = kflash ? 1 - (U.t - kflash) / 260.0f : 0;
  if (k < 0) k = 0;
  if (k > 0) U.animating = 1;
  circle(&U.fb, cx, cy, R + (int)(k * 10), rgb(255, 255, 255), 14 + (int)(k * 40));
  circle(&U.fb, cx, cy, R - 4, rgb(7, 9, 13), 150);
  rect_a(&U.fb, cx - 2, cy - R + 6, 4, 2 * R - 12, rgb(255, 255, 255), 30);
  rect_a(&U.fb, cx - R + 6, cy - 2, 2 * R - 12, 4, rgb(255, 255, 255), 30);
  circle(&U.fb, cx, cy, 30 + (int)(k * 14), C_ACC, 60 + (int)(k * 160));
  circle(&U.fb, cx, cy, 8, C_TEXT, 200);
  /* rhythm: dots spaced by the real gaps */
  if (nk) {
    int x = U.fb.w / 2 - 150;
    for (int i = 0; i < nk; i++) {
      if (i) {
        int g = (int)(ktime[i] - ktime[i - 1]) / 12;
        x += g < 14 ? 14 : g > 60 ? 60 : g;
      }
      if (x < U.fb.w - 30) circle(&U.fb, x, 300, 6, C_ACC, 255);
    }
  }
  if (!can) return;
  int fx = U.px - U.fb.ox, fy = U.py - U.fb.oy, dx = fx - cx, dy = fy - cy;
  if (U.pressed && dx * dx + dy * dy < (R + 40) * (R + 40) && nk < MAXLEN / 2) {
    kq[nk] = (char)('1' + (dx > 0) + 2 * (dy > 0));
    ktime[nk++] = U.t;
    kflash = U.t;
    shake_t0_set = 0;
    msg[0] = 0;
    U.scroll_owner = ui_id("lock-knock", 0);
  }
  /* a quiet moment ends the knock */
  if (nk && !U.down) {
    uint64_t idle = U.t - ktime[nk - 1];
    if (idle > 1400) { knock_encode(); busy = 1; }
    else ui_wake((int)(1400 - idle) + 5);
  }
}

static int batt_cap = -1, batt_chg, batt_full;
static uint64_t batt_t;

/* the face: big clock, date, battery and radios; nothing about the owner */
/* ------------------------------------------------------------ pattern */
#define PG 130   /* dot spacing */
#define PCAP 46  /* the finger takes a dot within this distance */
#define PMAG 84  /* ...and the line end is pulled toward it from here */
static float pat_t[9];     /* when each dot was taken (ms), for its pop */
static float pfx, pfy;     /* finger at the previous frame */

static void pat_take(int k) {
  for (int q = 0; q < npat; q++) if (pat[q] == k) return;
  if (npat >= 9) return;
  pat[npat++] = k;
  pat_t[k] = (float)U.t;
  hap(HAP_TICK);
}

/* every dot the finger crossed since the last frame, in path order: a quick
 * stroke can no longer jump over a dot it really passed */
static void pat_sweep(int gx, int gy, float ax, float ay, float bx, float by) {
  int ks[9], n = 0;
  float ts[9];
  float dx = bx - ax, dy = by - ay, L2 = dx * dx + dy * dy;
  for (int k = 0; k < 9; k++) {
    float cx = gx + k % 3 * PG, cy = gy + k / 3 * PG;
    float t = L2 > 0 ? ((cx - ax) * dx + (cy - ay) * dy) / L2 : 0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    float ex = ax + dx * t - cx, ey = ay + dy * t - cy;
    if (ex * ex + ey * ey < PCAP * PCAP) {
      int i = n++;
      while (i > 0 && ts[i - 1] > t) { ts[i] = ts[i - 1]; ks[i] = ks[i - 1]; i--; }
      ts[i] = t; ks[i] = k;
    }
  }
  for (int i = 0; i < n; i++) pat_take(ks[i]);
}

static uint32_t pat_col(int q, uint32_t base) { (void)q; return base; }

static void pattern_draw(int can, float sx) {
  int gx = U.fb.w / 2 - PG + (int)sx, gy = 380;
  float fx = (float)(U.px - U.fb.ox), fy = (float)(U.py - U.fb.oy);
  if (can && U.pressed) { npat = 0; shake_t0_set = 0; msg[0] = 0; pfx = fx; pfy = fy; }
  if (can && U.down) {
    pat_sweep(gx, gy, pfx, pfy, fx, fy);
    pfx = fx; pfy = fy;
    U.scroll_owner = ui_id("lock-pat", 0);
  }
  int bad = shake_t0_set, verifying = busy != 0;
  uint32_t base = bad ? C_BAD : C_ACC;
  /* while the check runs the line breathes instead of the screen freezing */
  float pulse = verifying ? 0.55f + 0.45f * sinf((float)U.t / 140.0f) : 1;
  int la = (int)(255 * pulse);
  for (int q = 1; q < npat; q++) {
    float ax = gx + pat[q - 1] % 3 * PG, ay = gy + pat[q - 1] / 3 * PG, bx = gx + pat[q] % 3 * PG, by = gy + pat[q] / 3 * PG;
    uint32_t c = pat_col(q, base);
    line_aa(&U.fb, ax, ay, bx, by, 6, c, la);       /* core */
  }
  if (can && U.down && npat) {
    /* the loose end follows the finger, drawn toward a free dot as it nears */
    float ax = gx + pat[npat - 1] % 3 * PG, ay = gy + pat[npat - 1] / 3 * PG, ex = fx, ey = fy, best = PMAG;
    for (int k = 0; k < 9; k++) {
      int used = 0;
      for (int q = 0; q < npat; q++) used |= pat[q] == k;
      if (used) continue;
      float cx = gx + k % 3 * PG, cy = gy + k / 3 * PG, d = sqrtf((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy));
      if (d < best) {
        best = d;
        float m = 1 - d / PMAG;
        m = m * m * 0.9f;
        ex = fx + (cx - fx) * m;
        ey = fy + (cy - fy) * m;
      }
    }
    uint32_t c = pat_col(npat, base);
    line_aa(&U.fb, ax, ay, ex, ey, 16, c, 30);
    line_aa(&U.fb, ax, ay, ex, ey, 5, c, 190);
    disc_aa(&U.fb, ex, ey, 5, c, 230);
  }
  for (int k = 0; k < 9; k++) {
    float cx = gx + k % 3 * PG, cy = gy + k / 3 * PG;
    int q = -1;
    for (int i = 0; i < npat; i++) if (pat[i] == k) q = i;
    if (q < 0) {
      disc_aa(&U.fb, cx, cy, 30, rgb(255, 255, 255), 10);
      disc_aa(&U.fb, cx, cy, 7, C_TEXT, 150);
      continue;
    }
    /* taken: a pop that settles in ~180 ms */
    float a = ((float)U.t - pat_t[k]) / 180.0f;
    if (a < 1) U.animating = 1;
    if (a > 1) a = 1;
    float pop = 1 + 0.35f * sinf(a * 3.14159f);
    uint32_t c = pat_col(q, base);
    disc_aa(&U.fb, cx, cy, 30 * pop, c, (int)(46 * pulse));
    disc_aa(&U.fb, cx, cy, 20 * pop, c, (int)(40 * pulse));
    disc_aa(&U.fb, cx, cy, 11 * pop, c, 255);
    disc_aa(&U.fb, cx, cy, 4, rgb(255, 255, 255), 230);
  }
  if (can && U.released && npat && npat < 4 && (mode == L_ENTER || mode == L_OLD)) {
    /* fewer than 4 dots can never be the pattern (setup requires 4): a stray
     * touch is dropped quietly instead of costing a try */
    if (npat >= 2) snprintf(msg, sizeof msg, "Connect at least 4 dots");
    npat = 0;
  } else if (can && U.released && npat) {
    for (int q = 0; q < npat; q++) code[q] = '1' + pat[q];
    code[npat] = 0;
    busy = 1;
  }
  if (can && U.down) U.animating = 1;
}

static void face_draw(float a) {
  if (a <= 0.01f) return;
  int al = (int)(a * 255);
  if (!batt_t || U.t - batt_t > 30000) {
    batt_t = U.t;
    FILE *f = fopen("/sys/class/power_supply/battery/capacity", "r");
    if (f) { fscanf(f, "%d", &batt_cap); fclose(f); }
    char st[24] = "";
    f = fopen("/sys/class/power_supply/battery/status", "r");
    if (f) { fgets(st, sizeof st, f); fclose(f); }
    batt_full = !strncmp(st, "Full", 4);
    batt_chg = batt_full || !strncmp(st, "Charging", 8);
  }
  /* this week, today lit */
  {
    time_t now = time(0);
    struct tm tm;
    localtime_r(&now, &tm);
    int wd = (tm.tm_wday + 6) % 7; /* Monday first */

    int cw = 52, x0 = U.fb.w / 2 - cw * 7 / 2, y = 300;
    for (int i = 0; i < 7; i++) {
      time_t di = now + (time_t)(i - wd) * 86400;
      struct tm dt;
      localtime_r(&di, &dt);
      char n[4];
      snprintf(n, sizeof n, "%d", dt.tm_mday);
      int cx = x0 + i * cw + cw / 2, today = i == wd;
      if (today) rrect(&U.fb, cx - 21, y - 6, 42, 70, 21, C_ACC, al);
      const char *dl = tr_wday_letter(i);
      int w1 = text_width(F_UI, 15, dl), w2 = text_width(F_UI, 21, n);
      text(&U.fb, F_UI, 15, cx - w1 / 2, y + 4, dl, today ? C_TEXT : C_MUTED, al);
      text(&U.fb, F_UI, 21, cx - w2 / 2, y + 26, n, C_TEXT, today ? al : al * 200 / 255);
    }
  }
  /* battery ring */
  int bx = U.fb.w / 2, by = 520, br = 64;
  circle(&U.fb, bx, by, br, rgb(255, 255, 255), al * 18 / 255);
  circle(&U.fb, bx, by, br - 8, rgb(7, 9, 13), al * 170 / 255);
  if (batt_cap >= 0) {
    uint32_t bc = batt_cap <= 15 ? C_BAD : batt_chg ? C_GOOD : C_ACC;
    int steps = batt_cap * 72 / 100;
    for (int i = 0; i < steps; i++) { /* beads around the ring, clockwise from the top */
      float an = -1.5707963f + i * 6.2831853f / 72;
      circle(&U.fb, bx + (int)((br - 4) * cosf(an)), by + (int)((br - 4) * sinf(an)), 3, bc, al);
    }
    char b[16];
    snprintf(b, sizeof b, "%d%%", batt_cap);
    text_center(&U.fb, F_LIGHT, 28, by - 20, b, C_TEXT, al);
    text_center(&U.fb, F_UI, 14, by + 14, batt_full ? "Full" : batt_chg ? "charging" : "battery", C_MUTED, al);
  }
  /* radios */
  const char *ns = net_state();
  int link = net_link(); /* say what the radio is doing, not only that it is on */
  const char *wl = !S.wifi ? "Wi-Fi off" : link == 2 ? "Hotspot" : link == 1 ? "Wi-Fi connected" : ns && ns[0] ? "Wi-Fi searching" : "Wi-Fi on";
  const char *bl = S.bt ? "Bluetooth on" : "BT off";
  /* each chip fits its words (Arabic runs longer), the pair stays centred */
  int chip_y = 640, gap = 14, cw = text_width(F_UI, 16, wl) + 58, cw1 = text_width(F_UI, 16, bl) + 58;
  int x0 = (U.fb.w - cw - gap - cw1) / 2;
  rrect(&U.fb, x0, chip_y, cw, 36, 18, rgb(255, 255, 255), al * 16 / 255);
  icon_draw(&U.fb, IC_WIFI, x0 + 24, chip_y + 18, 16, S.wifi ? C_TEXT : C_MUTED, al);
  text(&U.fb, F_UI, 16, x0 + 40, chip_y + 10, wl, S.wifi ? C_TEXT : C_MUTED, al);
  int x1 = x0 + cw + gap;
  cw = cw1;
  rrect(&U.fb, x1, chip_y, cw, 36, 18, rgb(255, 255, 255), al * 16 / 255);
  icon_draw(&U.fb, IC_BLUETOOTH, x1 + 24, chip_y + 18, 16, S.bt ? C_TEXT : C_MUTED, al);
  text(&U.fb, F_UI, 16, x1 + 40, chip_y + 10, bl, S.bt ? C_TEXT : C_MUTED, al);
  /* hint: a chevron that rises once after the screen wakes */
  static uint64_t shown;
  if (!shown || U.t - shown > 60000) shown = U.t;
  float h = (U.t - shown) / 1000.0f, lift = 0;
  if (h < 1.6f) { lift = sinf(h * 3.926991f) * 8 * (1 - h / 1.6f); U.animating = 1; }
  int hy = 712 - (int)fabsf(lift);
  for (int i = -6; i <= 6; i++) /* up chevron */
    circle(&U.fb, U.fb.w / 2 + i * 2, hy + (i < 0 ? -i : i), 2, C_MUTED, al);
  text_center(&U.fb, F_UI, 16, 728, "Touch or swipe up to unlock", C_MUTED, al);
}

void lock_draw(void) {
  if (!bg.back) paint_bg();
  if (leaving) {
    leave += U.dt / 280.0f;
    if (leave >= 1) { mode = L_OPEN; leaving = 0; leave = 0; npat = 0; U.focus = 0; return; }
    U.animating = 1;
  }
  float e = ease_out(leave);
  int oy = -(int)(e * U.fb.h);
  U.fb.oy = oy;
  clip_reset(&U.fb);
  U.fb.oy = oy;
  blit(&U.fb, &bg, 0, 0, 0, 0, U.fb.w, U.fb.h);
  if (leaving) U.pressed = U.released = 0; /* no input while sliding away */

  time_t now = time(0);
  struct tm tm;
  localtime_r(&now, &tm);
  char t[16], d[48];
  strftime(t, sizeof t, "%H:%M", &tm);
  fmt_date(d, sizeof d, &tm);
  /* face <-> unlock method */
  if (mode != L_ENTER) face = 0;
  if (face && !leaving && U.pressed) {
    face = 0;
    /* a pattern can be drawn straight away: this touch already starts it */
    if (cur_type == LOCK_PATTERN) fv = 0;
    else U.pressed = 0;
  }
  if (!face && U.key == K_BACK && mode == L_ENTER && !strlen(code) && !nk) { face = 1; U.key = K_NONE; }
  float tgt = face ? 1 : 0;
  if (fv != tgt) {
    float st = U.dt / 220.0f;
    fv = fv < tgt ? (fv + st > tgt ? tgt : fv + st) : (fv - st < tgt ? tgt : fv - st);
    U.animating = 1;
  }
  float fe = ease_out(fv);
  int clock_y = 70 + (int)(fe * 90);
  text_center(&U.fb, F_LIGHT, 72, clock_y, t, C_TEXT, 255);
  text_center(&U.fb, F_UI, 19, clock_y + 86, d, C_MUTED, 255);
  if (fe > 0.01f) {
    face_draw(fe);
    if (fe > 0.99f) { U.fb.oy = 0; clip_reset(&U.fb); return; }
  }
  /* the unlock method rises from below as the face fades */
  int rise = (int)(fe * 260);
  oy += rise;
  U.fb.oy = oy;
  clip_reset(&U.fb);
  U.fb.oy = oy;
  if (fe > 0.01f) U.pressed = U.released = 0;

  int it = (mode == L_NEW1 || mode == L_NEW2) ? new_type : cur_type; /* how this step is entered */
  static const char *noun[] = {"PIN", "password", "pattern", "knock"};
  char title[64];
  if (mode == L_ENTER && it == LOCK_PATTERN) snprintf(title, sizeof title, "%s", tr("Draw your pattern"));
  else if (mode == L_ENTER && it == LOCK_KNOCK) snprintf(title, sizeof title, "%s", tr("Knock your rhythm"));
  else if (mode == L_ENTER) snprintf(title, sizeof title, tr("Enter %s"), tr(noun[it]));
  else if (mode == L_OLD && wipe_cb) snprintf(title, sizeof title, tr("Enter %s to erase"), tr(noun[it]));
  else if (mode == L_OLD) snprintf(title, sizeof title, tr("Current %s"), tr(noun[it]));
  else if (mode == L_NEW1)
    snprintf(title, sizeof title, "%s", it == LOCK_PIN ? "New PIN (6-16 digits)" : it == LOCK_PASSWORD ? "New password (6+ characters)" : it == LOCK_KNOCK ? "Knock a rhythm (6+ taps)" : "Draw a new pattern (4+ dots)");
  else snprintf(title, sizeof title, tr("Repeat the %s"), tr(noun[it]));
  int wait = (mode == L_OLD || (mode == L_ENTER && !S.guard)) ? wait_left() : 0; /* the trap never shows a wait */
  char wmsg[64];
  if (wait) {
    snprintf(wmsg, sizeof wmsg, tr("Try again in %d:%02d"), wait / 60, wait % 60);
    ui_wake(1000 - (int)(U.t % 1000));
  }
  text_center(&U.fb, F_UI, 20, 214, busy ? "Verifying..." : title, busy ? C_ACC : C_TEXT, 255);

  float sx = 0; /* damped shake after a wrong entry */
  if (shake_t0_set) {
    float a = (U.t - shake_t0) / 1000.0f;
    if (a < 0.5f) { sx = sinf(a * 50) * 14 * (1 - a / 0.5f); U.animating = 1; }
    else { shake_t0_set = 0; npat = 0; }
  }
  if (wait) text_center(&U.fb, F_UI, 18, 282, wmsg, C_WARN, 255);
  else if (msg[0]) text_center(&U.fb, F_UI, 18, 282, msg, C_BAD, 255);
  int can = !busy && !wait && !leaving;
  int n = strlen(code);

  /* the code itself never mirrors: a pattern, a knock or a keypad must be the
   * same gesture in every language (Arabic phones keep 1 2 3 left to right) */
  int rtl = ui_rtl_now();
  if (it != LOCK_PASSWORD) ui_rtl(0);
  if (it == LOCK_KNOCK) {
    knock_draw(can, sx);
  } else if (it == LOCK_PATTERN) {
    pattern_draw(can, sx);
  } else if (it == LOCK_PASSWORD) {
    unsigned fid = ui_id("lock-pw", 0);
    if (can && U.focus != fid) U.focus = fid; /* keyboard always up */
    ui_field(fid, (rect_t){40 + (int)sx, 310, U.fb.w - 80, 52}, code, MAXLEN + 1, "", 1);
    if (can && U.kb_enter && strlen(code)) busy = 1;
  } else {
    int shown = n > 8 ? 8 : n, slots = n > 6 ? n : 6;
    if (slots > 8) slots = 8;
    int gap = 22, x0 = U.fb.w / 2 - (slots - 1) * gap / 2 + (int)sx;
    for (int i = 0; i < slots; i++) {
      if (i < shown) circle(&U.fb, x0 + i * gap, 258, 6, C_TEXT, 255);
      else circle(&U.fb, x0 + i * gap, 258, 5, C_MUTED, 110);
    }
    static const char *sub[10] = {0, 0, "ABC", "DEF", "GHI", "JKL", "MNO", "PQRS", "TUV", "WXYZ"};
    int cx0 = U.fb.w / 2 - 110, cy0 = 360, dx = 110, dy = 96;
    for (int k = 1; k <= 9; k++) {
      char l[2] = {(char)('0' + k), 0};
      if (key(k, cx0 + (k - 1) % 3 * dx, cy0 + (k - 1) / 3 * dy, l, sub[k]) && can && n < 16) { code[n] = l[0]; code[n + 1] = 0; }
    }
    n = strlen(code);
    if (key(0, cx0 + dx, cy0 + 3 * dy, "0", 0) && can && n < 16) { code[n] = '0'; code[n + 1] = 0; }
    if (key(10, cx0, cy0 + 3 * dy, "<", 0) && n && !busy) code[n - 1] = 0;
    if (key_lp == ui_id("lock-key", 10) && !busy) { code[0] = 0; key_lp = 0; } /* hold delete clears all */
    if (key(11, cx0 + 2 * dx, cy0 + 3 * dy, "OK", 0) && can && strlen(code)) busy = 1;
  }
  ui_rtl(rtl);
  if (U.key == K_BACK) {
    if (it == LOCK_KNOCK && nk) { nk = 0; crypto_wipe(kq, sizeof kq); }
    else if (it != LOCK_PATTERN && strlen(code) && it == LOCK_PIN && !busy) code[strlen(code) - 1] = 0;
    else if (changing && mode != L_ENTER) {
      mode = L_OPEN;
      changing = 0;
      wipe_cb = 0;
      U.focus = 0;
      crypto_wipe(first, sizeof first);
      crypto_wipe(code, sizeof code);
    }
  }

  if (busy == 1) { /* start the check off the screen thread */
    kdf_done = 0;
    if (pthread_create(&kdf_th, 0, kdf_job, 0) == 0) busy = 2;
    else { kdf_job(0); busy = 3; }
    U.animating = 1;
  } else if (busy >= 2) {
    U.animating = 1; /* keeps frames coming while it works */
    if (kdf_done) {
      if (busy == 2) pthread_join(kdf_th, 0);
      busy = 0;
      submit(kdf_res);
      if (relock) { relock = 0; lock_now(); }
    }
  }
  U.fb.oy = 0;
  clip_reset(&U.fb);
}

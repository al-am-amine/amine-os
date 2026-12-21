/* Settings: display, security, connectivity, device. */
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

#include "apps.h"
#include "i18n.h"
#include "bt.h"
#include "hid.h"
#include <unistd.h>
#include "lock.h"
#include "haptics.h"
#include "settings.h"
#include "sd.h"
#include "vault.h"
#include "guard.h"
#include "icons.h"

static int dirty;

/* called by the lock only after the owner's current code was verified */
static void factory_reset(void) {
  lock_reset();
  vault_reset();
  sd_reset_key();
  app_home();   /* leave Settings; the lock takes over for the new code */
  lock_init();  /* no code now: comes up in set-new-code (L_NEW1), never unlocked */
}

/* Everything Settings shows about the outside world (Bluetooth daemon, the
 * intrusion log, the kernel) is read by this thread, never by the frame:
 * one slow socket reply used to freeze the page mid-scroll, then jump. */
static pthread_mutex_t st_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t st_c = PTHREAD_COND_INITIALIZER;
static int st_started, st_kick, st_active;
static struct { int bt_conn, gtot, gq, kali_ok; char bt_host[32], kernel[96]; } st = {.bt_conn = -1};

static void *st_poll(void *a) {
  (void)a;
  char k[96] = "";
  read_str("/proc/sys/kernel/osrelease", k, sizeof k);
  for (;;) {
    char r[96], host[32];
    int on = bt_running(), conn = 0;
    if (on && hid_cmd("STATUS\n", r, sizeof r) == 0) {
      conn = r[3] == '1';
      snprintf(host, sizeof host, "%s", r[4] ? r + 5 : "-");
      host[strcspn(host, "\n")] = 0;
    } else snprintf(host, sizeof host, on ? "starting" : "off");
    int gt = guard_total(), gq = guard_queued(), ko = access("/data/alm/kali.where", F_OK) == 0;
    pthread_mutex_lock(&st_m);
    st.bt_conn = conn; st.gtot = gt; st.gq = gq; st.kali_ok = ko;
    snprintf(st.bt_host, sizeof st.bt_host, "%s", host);
    snprintf(st.kernel, sizeof st.kernel, "%s", k);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += 2;
    while (!st_kick) {
      if (!st_active) pthread_cond_wait(&st_c, &st_m); /* idle while Settings is closed */
      else if (pthread_cond_timedwait(&st_c, &st_m, &ts)) break;
    }
    st_kick = 0;
    pthread_mutex_unlock(&st_m);
    ui_wake(0);
  }
  return 0;
}

static void st_refresh(void) {
  pthread_mutex_lock(&st_m);
  st_kick = 1;
  pthread_cond_signal(&st_c);
  pthread_mutex_unlock(&st_m);
}

static void gen_psk(void) {
  static const char a[] = "abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  unsigned char r[12];
  FILE *f = fopen("/dev/urandom", "rb");
  if (!f || fread(r, 1, 12, f) != 12) { if (f) fclose(f); return; }
  fclose(f);
  for (int i = 0; i < 12; i++) S.ap_psk[i] = a[r[i] % (sizeof a - 1)]; /* 55 symbols: bias < 1% */
  S.ap_psk[12] = 0;
}

#define MX 14                 /* page margin */
#define CW (U.fb.w - 2 * MX)  /* card width */

static void title(int *y, const char *t) {
  *y += 18;
  ui_section_title(MX + 6, *y, t);
  *y += 26;
}

/* slider with an accent fill; returns 1 while the value changes */
static int slider(unsigned id, rect_t r, int *v, int lo, int hi) {
  int changed = 0;
  rect_t hit = {r.x - 12, r.y - 10, r.w + 24, r.h + 20};
  if (ui_drag(id, hit, 0, 0)) { /* sideways drag or a tap; vertical swipes scroll the page */
    int x = U.px - U.fb.ox - r.x;
    int nv = lo + (hi - lo) * (x < 0 ? 0 : x > r.w ? r.w : x) / r.w;
    if (nv != *v) { *v = nv; changed = 1; }
  }
  int ty = r.y + r.h / 2 - 3, fillw = (int)((float)(*v - lo) / (hi - lo) * r.w);
  rrect(&U.fb, r.x, ty, r.w, 6, 3, C_CARD2, 255);
  rrect(&U.fb, r.x, ty, fillw > 6 ? fillw : 6, 6, 3, C_ACC, 255);
  float hv = ui_anim(id, U.active == id ? 1 : 0, 20);
  circle(&U.fb, r.x + fillw, ty + 4, 14 + (int)(hv * 3), rgb(0, 0, 0), 70);
  circle(&U.fb, r.x + fillw, ty + 3, 13 + (int)(hv * 3), C_TEXT, 255);
  return changed;
}

/* segmented choice bound to a value table */
static int seg(unsigned id, int y, const char **labels, const int *vals, int n, int *cur) {
  int idx = -1;
  for (int i = 0; i < n; i++) if (vals[i] == *cur) idx = i;
  int ni = ui_segmented(id, (rect_t){MX, y, CW, 48}, labels, n, idx);
  if (ni >= 0 && ni != idx) { *cur = vals[ni]; return 1; }
  return 0;
}

/* row with a switch at the right */
static int toggle_row(unsigned id, int y, int icon, uint32_t tint, const char *t, int *v, int divider) {
  ui_row(id, (rect_t){MX, y, CW, ROW_H}, icon, tint, t, 0, 0, divider);
  return ui_toggle(id ^ 0x7099, MX + CW - 58 - 16, y + (ROW_H - 34) / 2, v);
}

static void hint(int *y, const char *t) {
  *y += 8;
  *y += ui_wrap(MX + 6, *y, CW - 12, t, 17, C_MUTED, F_UI);
}

static void set_draw(void) {
  pthread_mutex_lock(&st_m);
  int bt_conn = st.bt_conn, gtot = st.gtot, gq = st.gq, kali_ok = st.kali_ok;
  char bt_host[32], kernel[96];
  memcpy(bt_host, st.bt_host, sizeof bt_host);
  memcpy(kernel, st.kernel, sizeof kernel);
  pthread_mutex_unlock(&st_m);
  app_header("Settings");
  rect_t view = app_body();
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 1400;
  int off = ui_scroll(ui_id("set", 0), view, content_h);
  int y = view.y - off, y0 = y;
  char v[96];

  /* ----------------------------------------------------------- Language */
  title(&y, "Language");
  {
    static const char *ll[] = {"English", "العربية"};
    static const int lv[] = {0, 1};
    int L = S.lang;
    if (seg(ui_id("lang", 0), y, ll, lv, 2, &L)) {
      S.lang = L;
      settings_save();
      i18n_set(L); /* text, direction and the home screen change at once */
    }
    y += 48;
    hint(&y, "The whole interface, right to left in Arabic. The terminal stays in English.");
  }

  /* ------------------------------------------------------------ Display */
  title(&y, "Display");
  ui_card((rect_t){MX, y, CW, ROW_H + 54});
  snprintf(v, sizeof v, "%d%%", (S.brightness * 100 + 127) / 255);
  ui_row(ui_id("brt", 0), (rect_t){MX, y, CW, ROW_H}, IC_SUN, C_ACC, "Brightness", v, 0, 0);
  if (slider(ui_id("bright", 0), (rect_t){MX + 26, y + ROW_H + 8, CW - 52, 28}, &S.brightness, 8, 255)) {
    fb_backlight(S.brightness);
    dirty = 1;
  }
  y += ROW_H + 54;
  if (hap_present()) {
    title(&y, "Feedback");
    if (toggle_row(ui_id("hap", 0), y, IC_PHONE, C_PURP, "Vibrate on touch", &S.haptic, 0)) { if (S.haptic) hap(HAP_TOGGLE); dirty = 1; }
    y += ROW_H + 10;
  }
  title(&y, "Screen off after");
  static const char *tl[] = {"30s", "1m", "2m", "5m", "10m"};
  static const int tv[] = {30, 60, 120, 300, 600};
  if (seg(ui_id("tmo", 0), y, tl, tv, 5, &S.screen_off_s)) dirty = 1;
  y += 48;

  /* ----------------------------------------------------------- Security */
  title(&y, "Screen lock");
  {
    static const char *kl[] = {"PIN", "Password", "Pattern", "Knock"};
    static const int kv[] = {LOCK_PIN, LOCK_PASSWORD, LOCK_PATTERN, LOCK_KNOCK};
    int t = lock_type();
    if (seg(ui_id("ltype", 0), y, kl, kv, 4, &t)) lock_request_change(t);
    y += 58;
  }
  ui_card((rect_t){MX, y, CW, ROW_H * 2});
  if (ui_row(ui_id("chg", 0), (rect_t){MX, y, CW, ROW_H}, IC_LOCK, C_PURP, lock_has_code() ? "Change lock" : "Set lock", 0, 1, 1))
    lock_request_change(lock_type());
  if (ui_row(ui_id("lnow", 0), (rect_t){MX, y + ROW_H, CW, ROW_H}, IC_POWER, C_ACC, "Lock now", 0, 1, 0)) {
    vault_app_lock();
    lock_now();
  }
  y += ROW_H * 2;
  title(&y, "Lock after screen off");
  static const char *ll[] = {"Now", "30s", "5m", "30m"};
  static const int lv[] = {0, 30, 300, 1800};
  if (seg(ui_id("lck", 0), y, ll, lv, 4, &S.lock_after_s)) dirty = 1;
  y += 48;

  title(&y, "Intruder trap");
  {
    int rows = S.guard ? 4 : 1;
    ui_card((rect_t){MX, y, CW, ROW_H * rows});
    if (toggle_row(ui_id("grd", 0), y, IC_SHIELD, C_BAD, "Trap intruders", &S.guard, S.guard)) dirty = 1;
    if (S.guard) {
      int yy = y + ROW_H;
      static const char *gl[] = {"3", "5", "10"};
      static const int gv[] = {3, 5, 10};
      text(&U.fb, F_UI, 21, MX + 18, yy + 18, "After wrong codes", C_TEXT, 255);
      int idx = S.guard_tries <= 3 ? 0 : S.guard_tries <= 5 ? 1 : 2;
      int ni = ui_segmented(ui_id("gtr", 0), (rect_t){MX + CW - 170, yy + 9, 156, 40}, gl, 3, idx);
      if (ni != idx) { S.guard_tries = gv[ni]; dirty = 1; }
      rect(&U.fb, MX + 18, yy + ROW_H - 1, CW - 18, 1, C_LINE);
      yy += ROW_H;
      int tot = gtot, q = gq;
      snprintf(v, sizeof v, q ? tr("%d  (%d to send)") : "%d", tot, q);
      ui_row(ui_id("glog", 0), (rect_t){MX, yy, CW, ROW_H}, 0, 0, "Intrusions logged", v, 0, 1);
      yy += ROW_H;
      if (ui_row(ui_id("gtest", 0), (rect_t){MX, yy, CW, ROW_H}, 0, 0, "Send a test alert", 0, 1, 0)) {
        guard_test();
        ui_toast(S.alert_to[0] ? "Test alert queued" : "Set an alert address first");
      }
    }
    y += ROW_H * rows;
    if (S.guard) {
      hint(&y, "After the wrong codes the phone pretends to unlock into an ordinary-looking screen "
               "that asks for Wi-Fi. When it is online, an alert with the time, public IP and nearby "
               "networks goes to your address. Your real system stays locked.");
      y += 10;
      text(&U.fb, F_UI, 17, MX + 6, y, "Alert address  (ntfy URL, webhook, or tg:TOKEN:CHAT)", C_MUTED, 255);
      y += 24;
      if (ui_field(ui_id("gto", 0), (rect_t){MX, y, CW, 50}, S.alert_to, sizeof S.alert_to, "https://ntfy.sh/your-secret-topic", 0))
        dirty = 1;
      y += 50;
      const char *gs = guard_status();
      if (gs[0]) { y += 8; text(&U.fb, F_UI, 17, MX + 6, y, gs, C_WARN, 255); y += 20; }
    }
  }

  title(&y, "Motion");
  ui_card((rect_t){MX, y, CW, ROW_H});
  if (toggle_row(ui_id("mot", 0), y, IC_SHIELD, C_WARN, "Lock if dropped or snatched", &S.motion_lock, 0)) dirty = 1;
  y += ROW_H;
  hint(&y, "The motion sensor runs only while the phone is unlocked. A fall, or a run of hard jolts like someone grabbing it and running, locks at once.");

  title(&y, "USB");
  /* "No USB while locked" only means something while USB debugging is on */
  ui_card((rect_t){MX, y, CW, ROW_H * (S.adb ? 2 : 1)});
  if (toggle_row(ui_id("adb", 0), y, IC_TERMINAL, C_BLUE, "USB debugging", &S.adb, S.adb)) {
    dirty = 1;
    ui_toast(S.adb ? "adb on" : "adb stays off from next boot");
  }
  if (S.adb && toggle_row(ui_id("usbl", 0), y + ROW_H, IC_LOCK, C_PURP, "No USB while locked", &S.usb_lock, 0)) dirty = 1;
  y += ROW_H * (S.adb ? 2 : 1);
  hint(&y, "Keep USB debugging off unless you are developing: with it on, a cable gives shell access.");

  /* ------------------------------------------------------------- Wi-Fi */
  title(&y, "Wi-Fi");
  {
    static const char *wl[] = {"Off", "Connect", "Hotspot"};
    static const int wv[] = {0, 1, 2};
    int cur = net_mode();
    static int want = -1; /* the choice shows at once; the radio follows */
    if (want >= 0 && want == cur) want = -1;
    int shown = want >= 0 ? want : cur;
    if (seg(ui_id("wmode", 0), y, wl, wv, 3, &shown)) {
      if (shown == 2 && strlen(S.ap_psk) < 8) gen_psk();
      want = shown;
      net_set_mode(shown);
    }
    if (want >= 0) ui_wake(300);
    y += 48;
    const char *m = net_message();
    if (m[0]) { y += 10; text(&U.fb, F_UI, 17, MX + 6, y, m, C_WARN, 255); y += 18; }
    if (shown == 2) {
      y += 14;
      text(&U.fb, F_UI, 17, MX + 6, y, "Hotspot name", C_MUTED, 255);
      y += 22;
      if (ui_field(ui_id("apn", 0), (rect_t){MX, y, CW, 50}, S.ap_ssid, sizeof S.ap_ssid, "AL-AM-AMINE", 0)) dirty = 1;
      y += 62;
      text(&U.fb, F_UI, 17, MX + 6, y, "Password (8+ characters)", C_MUTED, 255);
      y += 22;
      static int show_psk;
      if (ui_field(ui_id("app", 0), (rect_t){MX, y, CW - 150, 50}, S.ap_psk, sizeof S.ap_psk, "password", !show_psk)) dirty = 1;
      if (ui_button(ui_id("aps", show_psk), (rect_t){MX + CW - 142, y, 68, 50}, show_psk ? "Hide" : "Show", B_NORMAL)) show_psk ^= 1;
      if (ui_button(ui_id("apg", 0), (rect_t){MX + CW - 68, y, 68, 50}, "New", B_NORMAL)) { gen_psk(); dirty = 1; }
      y += 62;
      if (ui_button(ui_id("apr", 0), (rect_t){MX, y, CW, 50}, "Apply name and password", B_ACCENT)) {
        settings_save();
        net_set_mode(2);
        ui_toast("Restarting hotspot");
      }
      y += 50;
      if (cur == 2) {
        y += 12;
        ui_card((rect_t){MX, y, CW, ROW_H * 2});
        snprintf(v, sizeof v, tr("%d connected"), net_ap_clients());
        ui_row(ui_id("apd", 0), (rect_t){MX, y, CW, ROW_H}, IC_HOTSPOT, C_ACC, "Devices", v, 0, 1);
        ui_row(ui_id("apa", 0), (rect_t){MX, y + ROW_H, CW, ROW_H}, 0, 0, "Address", "192.168.43.1", 0, 0);
        y += ROW_H * 2;
      }
    }
  }

  /* --------------------------------------------------------- Bluetooth */
  title(&y, "Bluetooth");
  {
    int rows = S.bt ? 4 : 1;
    ui_card((rect_t){MX, y, CW, ROW_H * rows});
    int b = S.bt;
    if (toggle_row(ui_id("btp", 0), y, IC_BLUETOOTH, C_BLUE, "Bluetooth", &b, S.bt)) {
      S.bt = b;
      dirty = 1;
      bt_power(b);
      st_refresh();
      ui_toast(b ? "Bluetooth starting" : "Bluetooth off");
    }
    if (S.bt) {
      if (toggle_row(ui_id("btv", 0), y + ROW_H, 0, 0, "Visible to new devices", &S.bt_visible, 1)) {
        dirty = 1;
        settings_save(); /* the keyboard service reads it from the file */
        bt_visible(S.bt_visible);
        if (S.bt_visible) { char r[32]; hid_cmd("DISCOVERABLE\n", r, sizeof r); }
      }
      ui_row(ui_id("btn", 0), (rect_t){MX, y + ROW_H * 2, CW, ROW_H}, 0, 0, "Name", "AL-AM-AMINE", 0, 1);
      ui_row(ui_id("btc", 0), (rect_t){MX, y + ROW_H * 3, CW, ROW_H}, 0, 0, "Keyboard typing to", bt_conn ? bt_host : "not connected", 0, 0);
    }
    y += ROW_H * rows;
  }

  /* ---------------------------------------------------------- Terminal */
  title(&y, "Terminal opens in");
  {
    static const char *tl2[] = {"AL-AM-AMINE", "Kali Linux"};
    static const int tv2[] = {0, 1};
    int tk = kali_ok ? S.term_kali : 0; /* Kali can't be the choice while it isn't installed */
    if (seg(ui_id("tk", 0), y, tl2, tv2, 2, &tk)) {
      if (tk && !kali_ok) ui_toast("Kali Linux not installed");
      else { S.term_kali = tk; dirty = 1; }
    }
    y += 48;
    hint(&y, kali_ok ? "Kali is installed: root shell, apt and the Kali repository. 'kali setup' adds tools."
                     : "Kali is not installed yet. Type 'kali' in the terminal once to unpack it.");
  }

  /* ------------------------------------------------------------ SD card */
  title(&y, "SD card");
  {
    int st = sd_state();
    long long fr, tot;
    sd_free(&fr, &tot);
    char v[48];
    if (st == SD_READY) snprintf(v, sizeof v, tr("%lld.%lld GB free"), fr / 1024, fr % 1024 * 10 / 1024);
    else snprintf(v, sizeof v, "%s", sd_message());
    int can_prep = st == SD_BLANK || st == SD_LOCKED || st == SD_ERROR;
    int rows = can_prep ? 2 : 1;
    ui_card((rect_t){MX, y, CW, ROW_H * rows});
    ui_row(ui_id("sd1", 0), (rect_t){MX, y, CW, ROW_H}, IC_FOLDER, st == SD_READY ? C_GOOD : C_BLUE, "Card", v, 0, rows > 1);
    static uint64_t sure_t;
    if (can_prep) {
      int sure = sure_t && U.t - sure_t < 4000;
      if (sure) U.wake_ms = 500;
      const char *lab = sd_prepare_armed() ? "Unlock to erase and encrypt" : sure ? "Tap again: erases the card" : "Erase and encrypt card";
      if (ui_row(ui_id("sd2", 0), (rect_t){MX, y + ROW_H, CW, ROW_H}, IC_SHIELD, C_BAD, lab, 0, 1, 0)) {
        if (sd_prepare_armed()) lock_now();
        else if (!sure) sure_t = U.t;
        else { sure_t = 0; sd_prepare_arm(1); lock_now(); } /* the owner's unlock supplies the key */
      }
    }
    y += ROW_H * rows;
    hint(&y, st == SD_READY ? "The whole card is encrypted. It holds your files, music, swap and copies of the vault."
                            : "The card is encrypted with your lock and this phone: on its own it reveals nothing.");
  }

  /* ------------------------------------------------------------ Device */
  title(&y, "Device");
  ui_card((rect_t){MX, y, CW, ROW_H * 3});
  ui_row(ui_id("dv1", 0), (rect_t){MX, y, CW, ROW_H}, IC_INFO, C_PURP, "System", "AL-AM-AMINE", 0, 1);
  ui_row(ui_id("dv2", 0), (rect_t){MX, y + ROW_H, CW, ROW_H}, IC_CHIP, C_BLUE, "Kernel", kernel, 0, 1);
  ui_row(ui_id("dv3", 0), (rect_t){MX, y + ROW_H * 2, CW, ROW_H}, IC_CHIP, C_ACC, "Hardware", "SC6820i · 430 MB", 0, 0);
  y += ROW_H * 3 + 30;

  /* ------------------------------------------------------------- Reset */
  title(&y, "Reset");
  ui_card((rect_t){MX, y, CW, ROW_H});
  {
    static uint64_t fr_t;
    int sure = fr_t && U.t - fr_t < 4000;
    if (sure) U.wake_ms = 500;
    if (ui_row(ui_id("frst", 0), (rect_t){MX, y, CW, ROW_H}, IC_TRASH, C_BAD,
               sure ? "Tap again to erase everything" : "Factory reset", 0, 1, 0)) {
      if (!sure) fr_t = U.t;
      else {
        fr_t = 0;
        lock_request_wipe(factory_reset); /* only the owner's current code erases */
      }
    }
  }
  y += ROW_H;
  hint(&y, "Asks for your current code, then erases the screen code, the vault and the card key, and asks you to set a new code. Saved vault entries and any encrypted card are lost.");

  content_h = y - y0;
  if (dirty && !U.down) { settings_save(); dirty = 0; }
}

static void set_enter(void) {
  pthread_mutex_lock(&st_m);
  st_active = 1;
  st_kick = 1;
  if (!st_started) {
    pthread_t t;
    if (pthread_create(&t, 0, st_poll, 0) == 0) { pthread_detach(t); st_started = 1; }
  }
  pthread_cond_signal(&st_c);
  pthread_mutex_unlock(&st_m);
}

static void set_leave(void) {
  pthread_mutex_lock(&st_m);
  st_active = 0;
  pthread_mutex_unlock(&st_m);
  settings_save(); /* text fields (hotspot name/password) are saved when leaving */
  U.focus = 0;
}

const app_t APP_SETTINGS = {"Settings", "wi-fi · bluetooth · security", 0, set_draw, set_enter, set_leave, 0, 0};

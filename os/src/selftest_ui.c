/* System → Self-test: runs /data/alm/bin/alm-selftest on a worker thread and
 * shows its PASS/WARN/FAIL lines. The UI never waits for it. */
#include "apps.h"
#include "i18n.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

#define NL 72
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static struct { char kind, text[72]; } L[NL]; /* kind: P W F (result) S (section) */
static int nl, busy, done, np, nw, nf;
static uint64_t ran_at;

/* drop ANSI colour codes */
static void plain(char *s) {
  char *w = s;
  for (char *r = s; *r; r++) {
    if (*r == 27) { while (*r && *r != 'm') r++; if (!*r) break; continue; }
    if (*r == '\n' || *r == '\r') continue;
    *w++ = *r;
  }
  *w = 0;
}

/* The script speaks English (it also runs in the terminal); its lines are
 * translated here by template: '*' stands for a value carried over as is. */
static const char *const TPL[][2] = {
  {"alm-shell (interface) running", "واجهة alm-shell تعمل"},
  {"framebuffer /dev/graphics/fb0", "ذاكرة العرض /dev/graphics/fb0"},
  {"touch screen input", "إدخال شاشة اللمس"},
  {"busybox applets", "أدوات busybox"},
  {"uptime *h *m, CPU *% idle", "مدة التشغيل * سا * د، المعالج خامل *%"},
  {"memory free * MB", "الذاكرة المتاحة * ميغابايت"},
  {"memory low: * MB free", "الذاكرة منخفضة: * ميغابايت متاحة"},
  {"zram swap active (* of * MB used)", "ذاكرة zram المضغوطة تعمل (* من * ميغابايت مستخدمة)"},
  {"zram swap off", "ذاكرة zram المضغوطة متوقفة"},
  {"/data free * MB", "المساحة المتاحة في /data: * ميغابايت"},
  {"/data getting full: * MB free", "/data تقترب من الامتلاء: * ميغابايت متاحة"},
  {"/data almost full: * MB free", "/data شبه ممتلئة: * ميغابايت متاحة"},
  {"/system uses * MB (stripped stock Android)", "/system يشغل * ميغابايت (Android مجرّد)"},
  {"/tmp is RAM (tmpfs)", "/tmp في الذاكرة (tmpfs)"},
  {"* is private (*)", "* خاص (*)"},
  {"* readable by others (*): chmod 600 *", "* مقروء للآخرين (*): chmod 600 *"},
  {"screen lock set", "قفل الشاشة مُعيَّن"},
  {"no screen lock set (Settings → Screen lock)", "لا يوجد قفل للشاشة (الإعدادات ← قفل الشاشة)"},
  {"system programs not world-writable", "برامج النظام غير قابلة للكتابة من الجميع"},
  {"world-writable: *", "قابل للكتابة من الجميع: *"},
  {"audio control socket root-only", "مقبس التحكم بالصوت للجذر فقط"},
  {"audio socket mode *", "صلاحيات مقبس الصوت *"},
  {"no network ports open to the outside", "لا منافذ شبكة مفتوحة للخارج"},
  {"listening to the network: *", "يستمع إلى الشبكة: *"},
  {"USB debugging on (adbd): turn it off in Settings when not developing", "تصحيح USB يعمل (adbd): أوقفه من الإعدادات خارج التطوير"},
  {"USB debugging off", "تصحيح USB متوقف"},
  {"tun device present", "جهاز tun موجود"},
  {"/dev/net/tun missing (created by 'kali')", "/dev/net/tun غير موجود (ينشئه 'kali')"},
  {"bluetoothd (BlueZ 4) running", "bluetoothd (BlueZ 4) يعمل"},
  {"exactly one Bluetooth daemon", "خدمة بلوتوث واحدة فقط"},
  {"* bluetoothd processes (a chroot started its own?)", "* عمليات bluetoothd (هل شغّل chroot نسخته؟)"},
  {"dbus system bus", "ناقل النظام dbus"},
  {"hci0 up: *", "hci0 يعمل: *"},
  {"hci0 not up: *", "hci0 لا يعمل: *"},
  {"keyboard daemon (pocket-hidd)", "خدمة لوحة المفاتيح (pocket-hidd)"},
  {"keyboard service restarts itself", "خدمة لوحة المفاتيح تعيد تشغيل نفسها"},
  {"keyboard service has no supervisor (restart Bluetooth)", "خدمة لوحة المفاتيح بلا مراقب (أعد تشغيل البلوتوث)"},
  {"speaker and keyboard announced once (bluetoothd plugins off)", "السمّاعة ولوحة المفاتيح مُعلنتان مرة واحدة (إضافات bluetoothd متوقفة)"},
  {"bluetoothd runs its own audio/input plugins: restart Bluetooth", "bluetoothd يشغّل إضافات الصوت والإدخال الخاصة به: أعد تشغيل البلوتوث"},
  {"visible to new devices", "ظاهر للأجهزة الجديدة"},
  {"not visible although Settings says visible", "غير ظاهر رغم أن الإعدادات تقول ظاهر"},
  {"hidden: only paired devices can connect (Settings → Bluetooth)", "مخفي: الأجهزة المقترنة فقط يمكنها الاتصال (الإعدادات ← بلوتوث)"},
  {"Bluetooth is off", "البلوتوث متوقف"},
  {"wlan0 up", "wlan0 يعمل"},
  {"address *", "العنوان *"},
  {"wlan0 has no IPv4 address (DHCP)", "wlan0 بلا عنوان IPv4 (DHCP)"},
  {"gateway * answers", "البوابة * تستجيب"},
  {"gateway * does not answer ping", "البوابة * لا تستجيب لـ ping"},
  {"no default route", "لا يوجد مسار افتراضي"},
  {"DNS works", "DNS يعمل"},
  {"DNS does not resolve", "DNS لا يحلّ الأسماء"},
  {"internet reachable", "الإنترنت متاح"},
  {"no answer from the internet (1.1.1.1)", "لا استجابة من الإنترنت (1.1.1.1)"},
  {"hotspot mode", "وضع نقطة الاتصال"},
  {"Wi-Fi is off", "Wi-Fi متوقف"},
  {"alm-audio running", "alm-audio يعمل"},
  {"alm-audio not running", "alm-audio لا يعمل"},
  {"engine answers its socket", "المحرّك يستجيب على مقبسه"},
  {"engine does not answer *", "المحرّك لا يستجيب على *"},
  {"output underruns: * (raise Audio → Buffer)", "انقطاعات المخرج: * (ارفع الصوت ← التخزين المؤقت)"},
  {"output underruns: *", "انقطاعات المخرج: *"},
  {"Wi-Fi audio input off", "إدخال الصوت عبر Wi-Fi متوقف"},
  {"Wi-Fi audio input is on (only when you use it)", "إدخال الصوت عبر Wi-Fi يعمل (فقط عند استخدامه)"},
  {"ALSA card sprdphone", "بطاقة ALSA sprdphone"},
  {"rootfs at *", "نظام الملفات في *"},
  {"native chroot runs Kali's glibc", "chroot الأصلي يشغّل glibc الخاص بـ Kali"},
  {"chroot refused: proot fallback in use", "رُفض chroot: يُستخدم proot بديلًا"},
  {"helpers installed (kali, alm-setup, alm-tools, alm-hw)", "الأدوات المساعدة مثبّتة (kali, alm-setup, alm-tools, alm-hw)"},
  {"helper * out of date (open 'kali' once)", "الأداة المساعدة * قديمة (افتح 'kali' مرة)"},
  {"package daemons blocked (policy-rc.d)", "خدمات الحزم ممنوعة (policy-rc.d)"},
  {"policy-rc.d missing: packages could start daemons", "policy-rc.d غير موجود: قد تشغّل الحزم خدمات"},
  {"* runs", "* يعمل"},
  {"* missing or broken", "* غير موجود أو معطوب"},
  {"room for tools: * MB", "مساحة للأدوات: * ميغابايت"},
  {"Kali has only * MB left", "بقي لـ Kali * ميغابايت فقط"},
  {"Kali not installed", "Kali غير مثبّت"},
  {"Kali not unpacked yet (type 'kali' in the terminal)", "Kali لم يُفكّ بعد (اكتب 'kali' في الطرفية)"},
  {"battery *% *, health *", "البطارية *% *، الحالة *"},
  {"temperature *.* C", "الحرارة *.* °م"},
  {"battery hot: * C", "البطارية ساخنة: * °م"},
  {"no process using much CPU", "لا عملية تستهلك المعالج كثيرًا"},
  {"busy: *", "مشغول: *"},
  {"Core", "الأساس"}, {"Memory and storage", "الذاكرة والتخزين"}, {"Security", "الأمان"},
  {"Bluetooth", "بلوتوث"}, {"Audio", "الصوت"}, {"Battery", "البطارية"},
};

/* match s against template t ('*' = any run); on success write the Arabic form */
static int tpl_match(const char *t, const char *s, const char **cap, int *len, int nc) {
  if (!*t) return !*s;
  if (*t == '*') {
    for (const char *e = s;; e++) {
      cap[nc] = s; len[nc] = (int)(e - s);
      if (e > s && tpl_match(t + 1, e, cap, len, nc + 1)) return 1;
      if (!*e) return 0;
    }
  }
  return *t == *s && tpl_match(t + 1, s + 1, cap, len, nc);
}
static const char *tr_line(const char *s, char *out, int cap_) {
  if (ui_lang != LANG_AR) return s;
  for (unsigned i = 0; i < sizeof TPL / sizeof TPL[0]; i++) {
    const char *cap[6];
    int len[6];
    if (!tpl_match(TPL[i][0], s, cap, len, 0)) continue;
    /* technical values (paths, addresses) keep their own left-to-right order:
     * an invisible LRM in front stops "/dev/x" showing as "dev/x/" */
    static const char LRM[] = "\xe2\x80\x8e";
    int o = 0, k = 0;
    for (const char *a = TPL[i][1]; *a && o < cap_ - 4; a++) {
      if ((*a == '*' && k < 6) || (*a == '/' && (a == TPL[i][1] || a[-1] == ' '))) { memcpy(out + o, LRM, 3); o += 3; }
      if (*a == '*' && k < 6) { for (int j = 0; j < len[k] && o < cap_ - 1; j++) out[o++] = cap[k][j]; k++; }
      else out[o++] = *a;
    }
    out[o] = 0;
    return out;
  }
  return s;
}

static void *run(void *arg) {
  (void)arg;
  FILE *p = popen("sh /data/alm/bin/alm-selftest 2>&1", "r");
  char line[256];
  int n = 0, a = 0, b = 0, c = 0;
  typeof(L[0]) tmp[NL];
  while (p && fgets(line, sizeof line, p)) {
    plain(line);
    char *s = line;
    while (*s == ' ') s++;
    if (!*s) continue;
    char k = 'S';
    if (!strncmp(s, "PASS", 4)) { k = 'P'; a++; s += 4; }
    else if (!strncmp(s, "WARN", 4)) { k = 'W'; b++; s += 4; }
    else if (!strncmp(s, "FAIL", 4)) { k = 'F'; c++; s += 4; }
    else if (strstr(s, "passed,")) continue; /* summary: we count ourselves */
    while (*s == ' ') s++;
    if (n < NL) { tmp[n].kind = k; snprintf(tmp[n].text, sizeof tmp[n].text, "%s", s); n++; }
  }
  if (p) pclose(p);
  pthread_mutex_lock(&m);
  memcpy(L, tmp, sizeof(tmp[0]) * n);
  nl = n; np = a; nw = b; nf = c;
  busy = 0; done = 1;
  pthread_mutex_unlock(&m);
  return 0;
}

static void start(void) {
  pthread_t t;
  busy = 1;
  if (pthread_create(&t, 0, run, 0) == 0) pthread_detach(t);
  else busy = 0;
  ran_at = U.t;
}

/* draws the section at *y (inside a scrolling page); returns nothing, moves *y */
void selftest_section(int *y) {
  int W = U.fb.w;
  pthread_mutex_lock(&m);
  int b = busy, d = done, n = nl, a = np, w = nw, f = nf;
  pthread_mutex_unlock(&m);

  text(&U.fb, F_UI, 15, 22, *y, "SELF-TEST", C_MUTED, 255);
  *y += 26;
  rrect(&U.fb, 14, *y, W - 28, 76, 14, C_CARD, 255);
  char s[128];
  if (b) snprintf(s, sizeof s, "Checking every part of the system...");
  else if (d) snprintf(s, sizeof s, tr("%d passed  ·  %d warnings  ·  %d failed"), a, w, f);
  else snprintf(s, sizeof s, "Services, security, radios, audio, Kali");
  text(&U.fb, F_UI, 17, 30, *y + 12, d || b ? (f ? "Problems found" : w ? "Working, with notes" : b ? "Running" : "All good")
                                            : "Check the whole system",
       !d || b ? C_TEXT : f ? C_BAD : w ? C_WARN : C_GOOD, 255);
  text(&U.fb, F_UI, 15, 30, *y + 44, s, C_MUTED, 255);
  if (b) {
    for (int i = 0; i < 3; i++) disc_aa(&U.fb, W - 80 + i * 16, *y + 38, 4, C_ACC, (int)(U.t / 160 + i) % 3 == 0 ? 255 : 90);
    ui_wake(160);
  } else if (ui_button(ui_id("st-run", 0), (rect_t){W - 112, *y + 16, 84, 44}, d ? "Again" : "Run", B_ACCENT)) start();
  *y += 88;
  if (!d || b) return;

  for (int i = 0; i < n; i++) {
    pthread_mutex_lock(&m);
    char k = L[i].kind, t[72];
    memcpy(t, L[i].text, sizeof t);
    pthread_mutex_unlock(&m);
    char ar[256];
    const char *tt = tr_line(t, ar, sizeof ar);
    if (k == 'S') {
      text(&U.fb, F_UI, 15, 26, *y + 6, tt, C_PURP, 255);
      *y += 30;
      continue;
    }
    uint32_t c = k == 'P' ? C_GOOD : k == 'W' ? C_WARN : C_BAD;
    disc_aa(&U.fb, 32, *y + 11, 4.5f, c, 255);
    int h = ui_wrap(46, *y, W - 66, tt, 16, k == 'P' ? C_MUTED : C_TEXT, F_UI);
    *y += (h > 22 ? h : 22) + 6;
  }
  *y += 8;
}

/* Interface languages: lookup table, dates, direction. See i18n.h. */
#include "i18n.h"
#include "ui.h"
#include <stdio.h>
#include <string.h>

int ui_lang;
extern const char *const AR_CAT[][2];
extern const int AR_CAT_N;

#define HB 4096 /* power of two, > 2 x catalogue */
static short slot[HB];

static unsigned h_str(const char *s) {
  unsigned h = 2166136261u;
  while (*s) h = (h ^ (unsigned char)*s++) * 16777619u;
  return h;
}

static void build(void) {
  for (int i = 0; i < HB; i++) slot[i] = -1;
  for (int i = 0; i < AR_CAT_N; i++) {
    unsigned h = h_str(AR_CAT[i][0]) & (HB - 1);
    while (slot[h] >= 0 && strcmp(AR_CAT[slot[h]][0], AR_CAT[i][0])) h = (h + 1) & (HB - 1);
    slot[h] = (short)i;
  }
}

const char *tr(const char *s) {
  if (ui_lang != LANG_AR || !s || !*s) return s;
  unsigned char c0 = (unsigned char)s[0];
  if (c0 >= 0xD8 && c0 <= 0xDB) return s; /* already Arabic */
  unsigned h = h_str(s) & (HB - 1);
  for (int k = 0; k < HB && slot[h] >= 0; k++) {
    if (!strcmp(AR_CAT[slot[h]][0], s)) return AR_CAT[slot[h]][1];
    h = (h + 1) & (HB - 1);
  }
  return s;
}

void i18n_init(void) {
  build();
  gfx_tr = tr;
}

/* --------------------------------------------------------------- dates */
static const char *EN_DAY[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *EN_MON[] = {"January", "February", "March", "April", "May", "June",
                               "July", "August", "September", "October", "November", "December"};
static const char *AR_DAY[] = {"الأحد", "الإثنين", "الثلاثاء", "الأربعاء", "الخميس", "الجمعة", "السبت"};
/* the month names used in Algeria (the phone's time zone) */
static const char *AR_MON[] = {"جانفي", "فيفري", "مارس", "أفريل", "ماي", "جوان",
                               "جويلية", "أوت", "سبتمبر", "أكتوبر", "نوفمبر", "ديسمبر"};

void fmt_date(char *out, int cap, const struct tm *tm) {
  if (ui_lang == LANG_AR) snprintf(out, cap, "%s، %d %s", AR_DAY[tm->tm_wday], tm->tm_mday, AR_MON[tm->tm_mon]);
  else snprintf(out, cap, "%s, %d %s", EN_DAY[tm->tm_wday], tm->tm_mday, EN_MON[tm->tm_mon]);
}

void fmt_day_month(char *out, int cap, const struct tm *tm, int year) {
  char mon[4];
  if (ui_lang == LANG_AR) {
    if (year) snprintf(out, cap, "%d %s %d", tm->tm_mday, AR_MON[tm->tm_mon], 1900 + tm->tm_year);
    else snprintf(out, cap, "%d %s", tm->tm_mday, AR_MON[tm->tm_mon]);
    return;
  }
  snprintf(mon, sizeof mon, "%.3s", EN_MON[tm->tm_mon]);
  if (year) snprintf(out, cap, "%d %s %d", tm->tm_mday, mon, 1900 + tm->tm_year);
  else snprintf(out, cap, "%d %s", tm->tm_mday, mon);
}

const char *tr_wday_letter(int i) { /* Monday first */
  static const char *en[] = {"M", "T", "W", "T", "F", "S", "S"};
  static const char *ar[] = {"ن", "ث", "ر", "خ", "ج", "س", "ح"};
  return (ui_lang == LANG_AR ? ar : en)[i % 7];
}

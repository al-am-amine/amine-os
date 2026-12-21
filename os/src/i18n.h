/* AL-AM-AMINE interface languages: English (the source strings) and Arabic.
 * Strings drawn with text()/text_width()/ui_wrap() are translated on the way
 * to the screen; formats with numbers go through tr() before snprintf; user
 * data is drawn with text_raw(). Arabic mirrors the whole layout (RTL). */
#pragma once
#include <time.h>

enum { LANG_EN = 0, LANG_AR = 1 };
extern int ui_lang;

void i18n_init(void);                  /* hooks the translator into the text engine */
void i18n_set(int lang);               /* switch now: translation + mirroring + cached surfaces */
const char *tr(const char *s);         /* translation of an interface string (s itself if none) */
void fmt_date(char *out, int cap, const struct tm *tm);       /* "Saturday, 12 December" */
void fmt_day_month(char *out, int cap, const struct tm *tm, int year); /* "12 Dec 2026" */
const char *tr_wday_letter(int monday_first_index);          /* M T W ... */
int  ui_rtl_now(void);                 /* is the layout mirrored right now */
void ui_rtl(int on);                   /* mirror (or not) what is drawn and touched from here on */

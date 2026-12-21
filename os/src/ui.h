/* AL-AM-AMINE UI toolkit: immediate-mode widgets, input, animation, keyboard. */
#pragma once
#include "gfx.h"

/* AL-AM-AMINE palette: a personal security device. Graphite-navy surfaces,
 * one calm signal blue for actions, green only for "secure", amber warns,
 * red is danger. Gradients stay inside the blue family. */
#define C_BG     rgb(8, 10, 14)
#define C_BG2    rgb(13, 16, 22)
#define C_CARD   rgb(19, 23, 31)
#define C_CARD2  rgb(30, 36, 47)
#define C_LINE   rgb(40, 48, 62)
#define C_TEXT   rgb(236, 241, 247)
#define C_MUTED  rgb(146, 157, 174)
#define C_ACC    rgb(64, 156, 255)   /* signal blue: primary action */
#define C_ACC2   rgb(22, 58, 104)    /* deep blue: pressed / fills */
#define C_PURP   rgb(112, 122, 255)  /* indigo: second tone */
#define C_PURP2  rgb(36, 40, 96)
#define C_BLUE   rgb(56, 204, 232)   /* cyan: third tone */
#define C_BLUE2  rgb(14, 62, 78)
#define C_WARN   rgb(255, 186, 73)
#define C_BAD    rgb(255, 92, 102)
#define C_GOOD   rgb(52, 211, 153)

enum { F_UI = 0, F_MONO = 1, F_LIGHT = 2 };

typedef struct { int x, y, w, h; } rect_t;

enum { K_NONE, K_BACK, K_HOME, K_MENU, K_POWER, K_VOLUP, K_VOLDN, K_PWRMENU, K_SHOT, K_MUTE, K_BRIGHT };

typedef struct {
  fb_t fb;
  /* pointer */
  int down, px, py, pressed, released, sx, sy; /* sx,sy: where the press started */
  int moved;                                  /* travelled > slop since press */
  float vy;                                   /* finger velocity px/ms (for flings) */
  unsigned active, scroll_owner;              /* widget that owns the gesture */
  int key;                                    /* hardware key pressed this frame */
  /* frame */
  int animating;                              /* someone needs another frame */
  int wake_ms;                                /* idle: redraw again after this many ms (0 = default 1 s) */
  uint64_t t, dt;
  /* text input */
  unsigned focus;
  char *kb_buf;
  int kb_cap, kb_shift, kb_page, kb_visible;
  float kb_anim;
  int kb_enter;                               /* enter pressed this frame */
  int kb_raw;                                 /* terminal mode: keys become byte events */
  char kb_ev[128];                            /* pending raw key bytes (consumer clears kb_nev) */
  int kb_nev;
  /* every finger, for multi-touch typing */
  int ntap;                                   /* touches that ended this frame */
  struct { short x, y, sx, sy; uint64_t t0; } tap[8];
  int fdown[5];                               /* live fingers: position + where they started */
  short fx[5], fy[5], fsx[5], fsy[5];
  uint64_t ft0[5];
  int field_top, field_bot;                   /* focused field on screen last frame (0 = none) */
  uint64_t field_t;
  /* screen */
  int screen_on;
  int off_wait_ms;                            /* screen off: wake the loop after this many ms (-1 = only on input) */
  uint64_t last_input;
} ui_t;

extern ui_t U;

int  ui_init(void);
int  ui_wait(int timeout_ms);
void ui_wake(int ms); /* low-power timer: one more frame after ms */
void ui_watch_fd(int fd, int on); /* also wake on this descriptor */       /* poll input; returns 1 if something happened */
void ui_begin(void);
void ui_end(void);                  /* draws keyboard overlay, presents */

unsigned ui_id(const char *s, int n);
int  ui_hit(rect_t r);
float ui_anim(unsigned id, float target, float speed); /* smooth approach, keeps animating */
float ui_anim_set(unsigned id, float v);                 /* jump to v, no motion */
float ease_out(float t);

int  ui_button(unsigned id, rect_t r, const char *label, int style);
int  ui_button_lp(unsigned id, rect_t r, const char *label, int style, int *longpressed); /* *lp set once when held ~0.5s */
enum { B_NORMAL, B_ACCENT, B_GHOST, B_DANGER, B_LIST };
int  ui_tile(unsigned id, rect_t r, const char *title, const char *sub, uint32_t tint);
int  ui_scroll(unsigned id, rect_t view, int content_h); /* returns current offset; call before content */
int  ui_scroll_ex(unsigned id, rect_t view, int content_h, int draw_bar);
void ui_scroll_bar(unsigned id, rect_t view, int content_h);
int  ui_tile_logic(unsigned id, rect_t r, float *press); /* input only; returns clicked */
void ui_tile_paint(fb_t *fb, rect_t r, const char *title, const char *sub, uint32_t c0, uint32_t c1, float press);
void ui_label(int x, int y, const char *s, float px, uint32_t c);
int  ui_wrap(int x, int y, int w, const char *s, float px, uint32_t c, int font); /* returns height */
int  ui_field(unsigned id, rect_t r, char *buf, int cap, const char *hint, int secret);
void ui_toast(const char *msg);
void ui_toast_draw(void);
int  ui_kb_height(void);
void ui_kb_remember(const char *utf8); /* add to the keyboard's recent symbols */
int  ui_kb_target(void); /* final keyboard height (no animation): use it to size layouts */
void ui_screen(int on);
void ui_hold_awake(int on); /* the shell's wakelock "alm-shell" */
void ui_drawer_hint(void);

/* design kit */
int  ui_toggle(unsigned id, int x, int y, int *v);                 /* 58x34 switch; 1 when flipped */
int  ui_segmented(unsigned id, rect_t r, const char **labels, int n, int cur); /* returns index */
/* drag arbitration for sliders inside a scrolling page: returns 1 while the
 * widget owns the finger (follow U.px/U.py), 2 on a tap (jump to the release
 * point), 0 otherwise. axis 0: horizontal drags only, the page keeps vertical
 * swipes; axis 1: vertical, claimed at once only when grab says the press
 * landed on the knob. */
int  ui_drag(unsigned id, rect_t hit, int axis, int grab);
void ui_section_title(int x, int y, const char *t);
void ui_card(rect_t r);
int  ui_row(unsigned id, rect_t r, int icon, uint32_t icon_tint, const char *title, const char *value, int tappable,
            int divider);
#define ROW_H 68

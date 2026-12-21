/* AL-AM-AMINE graphics core: double-buffered framebuffer + TrueType text. */
#pragma once
#include <stdint.h>

typedef struct {
  int fd, w, h, stride_px, page;    /* page: which half of the virtual fb is shown */
  uint32_t *front, *mem;            /* mem = whole mapped fb (2 pages) */
  uint32_t *back;                   /* off-screen draw buffer (w*h) */
  int roff, goff, boff;             /* channel bit offsets */
  int cx0, cy0, cx1, cy1;           /* clip rectangle (exclusive max) */
  int ox, oy;                       /* translation applied to all drawing */
  int mirror;                       /* right-to-left: x runs from the right edge (layout mirrored, text kept readable) */
} fb_t;
/* mirror a span [x, x+w) of the logical layout into drawing coordinates */
#define FB_MX(fb, x, w) do { if ((fb)->mirror) (x) = (fb)->w - (x) - (w) - 2 * (fb)->ox; } while (0)

void clip(fb_t *fb, int x, int y, int w, int h); /* in translated coords; intersects */
void clip_reset(fb_t *fb);

int  fb_open(fb_t *fb);
void fb_present(fb_t *fb);          /* copy back buffer to hidden page and pan */
void fb_backlight(int level);       /* 0..255 */
void fb_blank(fb_t *fb, int off);

/* Pixels are stored in the panel's native order (this sprdfb panel: R at bit 0),
 * so presenting a frame is a plain memcpy. mix() is channel-symmetric. */
static inline uint32_t rgb(int r, int g, int b) { return 0xff000000u | (b << 16) | (g << 8) | r; }
/* blend a->b by t (0..255): two channels per multiply, no divisions */
static inline uint32_t mix(uint32_t a, uint32_t b, int t) {
  if (t <= 0) return a;
  if (t >= 255) return b;
  uint32_t k = (uint32_t)t + ((uint32_t)t >> 7), ik = 256 - k;
  uint32_t rb = (((a & 0xff00ffu) * ik + (b & 0xff00ffu) * k) >> 8) & 0xff00ffu;
  uint32_t g = (((a & 0xff00u) * ik + (b & 0xff00u) * k) >> 8) & 0xff00u;
  return 0xff000000u | rb | g;
}

void fill(fb_t *fb, uint32_t c);
void rect(fb_t *fb, int x, int y, int w, int h, uint32_t c);
void rect_a(fb_t *fb, int x, int y, int w, int h, uint32_t c, int alpha);
void rrect(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c, int alpha);
void vgrad(fb_t *fb, int y0, int y1, uint32_t top, uint32_t bottom);
void glow_line(fb_t *fb, int x0, int x1, int y, uint32_t c, int alpha);

/* text */
int  font_load(int slot, const char *path);
void font_fallback(const char *path); /* add a font searched for missing characters */
int  font_has(int ch);
int  text(fb_t *fb, int slot, float px, int x, int y, const char *utf8, uint32_t c, int alpha);
/* user data (names, SSIDs, file names): drawn as is, never translated */
int  text_raw(fb_t *fb, int slot, float px, int x, int y, const char *utf8, uint32_t c, int alpha);
int  text_width_raw(int slot, float px, const char *utf8);
/* the interface language hook: maps an interface string to its translation */
extern const char *(*gfx_tr)(const char *);
int  text_is_rtl(const char *utf8); /* first strong letter is right-to-left */
int  text_width(int slot, float px, const char *utf8);
void text_center(fb_t *fb, int slot, float px, int y, const char *s, uint32_t c, int alpha);

uint64_t now_ms(void);
int font_ascent(int slot, float px);
void circle(fb_t *fb, int cx, int cy, int r, uint32_t c, int alpha);
/* anti-aliased thick line with round caps (a capsule), sub-pixel endpoints */
void line_aa(fb_t *fb, float x0, float y0, float x1, float y1, float width, uint32_t c, int alpha);
/* anti-aliased disc with a sub-pixel centre and radius */
void disc_aa(fb_t *fb, float cx, float cy, float r, uint32_t c, int alpha);

/* off-screen surfaces: an fb_t whose back buffer is plain memory */
int  surf_init(fb_t *s, int w, int h);
void surf_free(fb_t *s);
/* opaque copy of src rect (sx,sy,w,h) to dst at (dx,dy); honours dst clip + offset */
void blit(fb_t *dst, const fb_t *src, int sx, int sy, int dx, int dy, int w, int h);
/* gradients */
void rrect_vg(fb_t *fb, int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, int alpha);
void hgrad3(fb_t *fb, int x, int y, int w, int h, uint32_t c0, uint32_t c1, uint32_t c2, int alpha);

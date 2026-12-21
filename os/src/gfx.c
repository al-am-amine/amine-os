#include "gfx.h"

/* ARM64 bionic's static-executable loader rejects a PT_TLS alignment < 64.
 * One 64-aligned thread-local raises the segment alignment to satisfy it. */
_Thread_local char __attribute__((aligned(64), used)) alm_tls_align_pad = 1;

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb/stb_truetype.h"

/* drawing-time counters for the ALM_TRACE frame line (microseconds) */
uint32_t prof_text, prof_rrect, prof_other;
int prof_on; /* set by ALM_TRACE: the timers cost a syscall each */
static inline uint32_t us_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000000u + t.tv_nsec / 1000); }

uint64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static void wr(const char *p, const char *v) {
  int f = open(p, O_WRONLY);
  if (f >= 0) { write(f, v, strlen(v)); close(f); }
}

void fb_backlight(int level) {
  char b[8];
  snprintf(b, sizeof b, "%d", level);
  wr("/sys/class/backlight/panel/brightness", b);
}

static int rowh_valid[2]; /* see fb_present: per-row hashes of what each page holds */
void fb_blank(fb_t *fb, int off) {
  ioctl(fb->fd, FBIOBLANK, off ? FB_BLANK_POWERDOWN : FB_BLANK_UNBLANK);
  rowh_valid[0] = rowh_valid[1] = 0; /* never trust the panel memory across a power cycle */
}

int fb_open(fb_t *fb) {
  memset(fb, 0, sizeof *fb);
  fb->fd = open("/dev/graphics/fb0", O_RDWR);
  if (fb->fd < 0) fb->fd = open("/dev/fb0", O_RDWR);
  if (fb->fd < 0) return -1;
  struct fb_var_screeninfo v;
  struct fb_fix_screeninfo f;
  ioctl(fb->fd, FBIOGET_VSCREENINFO, &v);
  ioctl(fb->fd, FBIOGET_FSCREENINFO, &f);
  fb->w = v.xres;
  fb->h = v.yres;
  fb->stride_px = f.line_length / 4;
  fb->roff = v.red.offset;
  fb->goff = v.green.offset;
  fb->boff = v.blue.offset;
  size_t len = (size_t)f.line_length * v.yres_virtual;
  fb->mem = mmap(0, len, PROT_READ | PROT_WRITE, MAP_SHARED, fb->fd, 0);
  if (fb->mem == MAP_FAILED) return -2;
  fb->back = malloc((size_t)fb->w * fb->h * 4);
  clip_reset(fb);
  ioctl(fb->fd, FBIOBLANK, FB_BLANK_UNBLANK);
  return 0;
}

/* Presenting is pipelined. On this panel FBIOPAN_DISPLAY blocks ~16.5 ms while
 * the frame is pushed to the LCD, so a flip thread does the pan while the UI
 * thread draws the next frame. Two pages: we only ever write the page whose
 * transfer has finished (the thread takes one request at a time). */
static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t pc = PTHREAD_COND_INITIALIZER;
static int pending = -1, panning, last_page = 0, flip_started;
static fb_t *flip_fb;

static void *flip_thread(void *arg) {
  (void)arg;
  /* real-time: the pan must be issued the moment a frame is ready. At normal
   * priority it sometimes waited behind other work, missed the panel's slot and
   * the frame showed 50 ms late: the "jump" in animations. It only sleeps in
   * the ioctl, so it costs no CPU. */
  struct sched_param sp = {.sched_priority = 10};
  sched_setscheduler(0, SCHED_FIFO, &sp);
  struct fb_var_screeninfo v;
  ioctl(flip_fb->fd, FBIOGET_VSCREENINFO, &v);
  for (;;) {
    pthread_mutex_lock(&pm);
    while (pending < 0) pthread_cond_wait(&pc, &pm);
    int page = pending;
    pending = -1;
    panning = 1;
    pthread_mutex_unlock(&pm);
    v.yoffset = page * flip_fb->h;
    v.activate = FB_ACTIVATE_VBL;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    if (ioctl(flip_fb->fd, FBIOPAN_DISPLAY, &v) < 0) {
      v.activate = FB_ACTIVATE_NOW | FB_ACTIVATE_FORCE;
      ioctl(flip_fb->fd, FBIOPUT_VSCREENINFO, &v);
    }
    clock_gettime(CLOCK_MONOTONIC, &b);
    pthread_mutex_lock(&pm);
    panning = 0;
    pthread_cond_broadcast(&pc);
    pthread_mutex_unlock(&pm);
    if (prof_on) {
      static long long lastb;
      long long us0 = a.tv_sec * 1000000LL + a.tv_nsec / 1000, us1 = b.tv_sec * 1000000LL + b.tv_nsec / 1000;
      fprintf(stderr, "pan took=%lld since=%lld\n", (us1 - us0) / 100, lastb ? (us1 - lastb) / 100 : 0);
      lastb = us1;
    }
  }
  return 0;
}

void fb_present(fb_t *fb) {
  if (!flip_started) {
    flip_fb = fb;
    pthread_t t;
    pthread_create(&t, 0, flip_thread, 0);
    flip_started = 1;
  }
  pthread_mutex_lock(&pm);
  /* The other page is free only once the pan to this one has RETURNED: the driver
   * waits there for the previous transfer (the other page) to finish. Copying as
   * soon as the request was taken wrote the next frame into the page still being
   * sent, so the panel showed new, then the frame before, then new again: the
   * flicker on every switch (keyboard layers, segmented controls, toggles). The
   * drawing itself still overlaps the transfer; only the copy waits. */
  while (pending >= 0 || panning) pthread_cond_wait(&pc, &pm);
  int next = last_page ^ 1;
  pthread_mutex_unlock(&pm);
  uint32_t *dst = fb->mem + (size_t)next * fb->h * fb->stride_px;
  /* Copy only the rows that differ from what this page already holds. The
   * panel memory is uncached: writing all 1.5 MB took ~7 ms of every frame,
   * while hashing the (cached) back buffer costs ~1 ms and most frames change
   * a small part of the screen. */
  static uint32_t rowh[2][2048];
  int valid = rowh_valid[next] && fb->h <= 2048;
  for (int y = 0; y < fb->h; y++) {
    const uint32_t *row = fb->back + (size_t)y * fb->w;
    uint32_t h = 2166136261u;
    for (int x = 0; x < fb->w; x++) h = (h ^ row[x]) * 16777619u; /* every pixel: no change can slip through */
    if (y < 2048) {
      if (valid && rowh[next][y] == h) continue;
      rowh[next][y] = h;
    }
    memcpy(dst + (size_t)y * fb->stride_px, row, fb->w * 4);
  }
  rowh_valid[next] = fb->h <= 2048;
  pthread_mutex_lock(&pm);
  pending = next;
  last_page = next;
  fb->page = next;
  pthread_cond_broadcast(&pc);
  pthread_mutex_unlock(&pm);
}

void clip_reset(fb_t *fb) { fb->cx0 = fb->cy0 = 0; fb->cx1 = fb->w; fb->cy1 = fb->h; fb->ox = fb->oy = 0; }

void clip(fb_t *fb, int x, int y, int w, int h) {
  FB_MX(fb, x, w);
  x += fb->ox; y += fb->oy;
  if (x > fb->cx0) fb->cx0 = x;
  if (y > fb->cy0) fb->cy0 = y;
  if (x + w < fb->cx1) fb->cx1 = x + w;
  if (y + h < fb->cy1) fb->cy1 = y + h;
  if (fb->cx0 < 0) fb->cx0 = 0;
  if (fb->cy0 < 0) fb->cy0 = 0;
  if (fb->cx1 > fb->w) fb->cx1 = fb->w;
  if (fb->cy1 > fb->h) fb->cy1 = fb->h;
}


void fill(fb_t *fb, uint32_t c) {
  size_t n = (size_t)fb->w * fb->h;
  for (size_t i = 0; i < n; i++) fb->back[i] = c;
}

void rect(fb_t *fb, int x, int y, int w, int h, uint32_t c) { rect_a(fb, x, y, w, h, c, 255); }

void rect_a(fb_t *fb, int x, int y, int w, int h, uint32_t c, int a) {
  FB_MX(fb, x, w);
  x += fb->ox; y += fb->oy;
  if (x < fb->cx0) { w -= fb->cx0 - x; x = fb->cx0; }
  if (y < fb->cy0) { h -= fb->cy0 - y; y = fb->cy0; }
  if (x + w > fb->cx1) w = fb->cx1 - x;
  if (y + h > fb->cy1) h = fb->cy1 - y;
  if (w <= 0 || h <= 0 || a <= 0) return;
  for (int j = 0; j < h; j++) {
    uint32_t *p = fb->back + (size_t)(y + j) * fb->w + x;
    if (a >= 255) for (int i = 0; i < w; i++) p[i] = c;
    else for (int i = 0; i < w; i++) p[i] = mix(p[i], c, a);
  }
}

/* Rounded rectangle with anti-aliased corners. */
static void rrect_rows(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c, uint32_t c2, int grad, int a);
void rrect(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c, int a) { rrect_rows(fb, x, y, w, h, r, c, c, 0, a); }
void rrect_vg(fb_t *fb, int x, int y, int w, int h, int r, uint32_t top, uint32_t bottom, int a) {
  rrect_rows(fb, x, y, w, h, r, top, bottom, 1, a);
}
static void rrect_rows_(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c0, uint32_t c2, int grad, int a);
static void rrect_rows(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c0, uint32_t c2, int grad, int a) {
  if (!prof_on) { rrect_rows_(fb, x, y, w, h, r, c0, c2, grad, a); return; }
  uint32_t t0 = us_now();
  rrect_rows_(fb, x, y, w, h, r, c0, c2, grad, a);
  prof_rrect += us_now() - t0;
}
/* Corner coverage per radius, computed once: cov[cy * r + cx] for the
 * quarter circle (cx, cy = 1..r measured from the straight edges inward). */
#define RMAX 96
static unsigned char *ctab[RMAX + 1];
static const unsigned char *corner_tab(int r) {
  if (r < 1 || r > RMAX) return 0;
  if (!ctab[r]) {
    unsigned char *t = malloc((size_t)(r + 1) * (r + 1));
    if (!t) return 0;
    for (int cy = 0; cy <= r; cy++)
      for (int cx = 0; cx <= r; cx++) {
        int cov = 255;
        if (cx && cy) {
          float d = sqrtf((float)(cx * cx + cy * cy)) - r;
          cov = d > 0.5f ? 0 : d > -0.5f ? (int)((0.5f - d) * 255) : 255;
        }
        t[cy * (r + 1) + cx] = (unsigned char)cov;
      }
    ctab[r] = t;
  }
  return ctab[r];
}

/* the same coverage as the table, for radii past RMAX (big circles were
 * drawn as plain squares: corner_tab gave up and the row took the band path) */
static inline int corner_cov(int r, int cx, int cy) {
  if (!cx || !cy) return 255;
  float d = sqrtf((float)(cx * cx + cy * cy)) - r;
  return d > 0.5f ? 0 : d > -0.5f ? (int)((0.5f - d) * 255) : 255;
}

static inline void span(uint32_t *p, int x0, int x1, uint32_t c, int a) {
  if (x0 >= x1) return;
  if (a >= 255) for (int xx = x0; xx < x1; xx++) p[xx] = c;
  else for (int xx = x0; xx < x1; xx++) p[xx] = mix(p[xx], c, a);
}

static void rrect_rows_(fb_t *fb, int x, int y, int w, int h, int r, uint32_t c0, uint32_t c2, int grad, int a) {
  uint32_t c = c0;
  FB_MX(fb, x, w);
  x += fb->ox; y += fb->oy;
  if (r * 2 > h) r = h / 2;
  if (r * 2 > w) r = w / 2;
  if (a <= 0 || w <= 0 || h <= 0) return;
  if (y >= fb->cy1 || y + h <= fb->cy0 || x >= fb->cx1 || x + w <= fb->cx0) return; /* wholly clipped */
  const unsigned char *tab = corner_tab(r);
  int j0 = fb->cy0 - y > 0 ? fb->cy0 - y : 0, j1 = fb->cy1 - y < h ? fb->cy1 - y : h;
  int cx0 = fb->cx0, cx1 = fb->cx1;
  for (int j = j0; j < j1; j++) {
    int yy = y + j;
    if (grad) c = mix(c0, c2, j * 255 / (h > 1 ? h - 1 : 1));
    uint32_t *p = fb->back + (size_t)yy * fb->w;
    int cy = j < r ? r - j : j >= h - r ? j - (h - r - 1) : 0;
    if (!cy) { /* straight band */
      span(p, x < cx0 ? cx0 : x, x + w > cx1 ? cx1 : x + w, c, a);
      continue;
    }
    const unsigned char *trow = tab ? tab + cy * (r + 1) : 0;
    /* left corner, middle, right corner */
    for (int i = 0; i < r; i++) {
      int xx = x + i;
      if (xx < cx0 || xx >= cx1) continue;
      int cov = trow ? trow[r - i] : corner_cov(r, r - i, cy);
      if (cov) p[xx] = mix(p[xx], c, cov * a / 255);
    }
    int m0 = x + r, m1 = x + w - r;
    span(p, m0 < cx0 ? cx0 : m0, m1 > cx1 ? cx1 : m1, c, a);
    for (int i = w - r; i < w; i++) {
      int xx = x + i;
      if (xx < cx0 || xx >= cx1) continue;
      int cov = trow ? trow[i - (w - r - 1)] : corner_cov(r, i - (w - r - 1), cy);
      if (cov) p[xx] = mix(p[xx], c, cov * a / 255);
    }
  }
}

/* Capsule rasteriser: each row visits only the pixels that can be within
 * R of the segment, so a long thin line costs its own area, not its box. */
void line_aa(fb_t *fb, float x0, float y0, float x1, float y1, float width, uint32_t c, int alpha) {
  if (alpha <= 0 || width <= 0) return;
  if (fb->mirror) { x0 = fb->w - x0 - 2 * fb->ox; x1 = fb->w - x1 - 2 * fb->ox; }
  x0 += fb->ox; x1 += fb->ox; y0 += fb->oy; y1 += fb->oy;
  float R = width * 0.5f, dx = x1 - x0, dy = y1 - y0, L2 = dx * dx + dy * dy;
  int ya = (int)floorf((y0 < y1 ? y0 : y1) - R - 1), yb = (int)ceilf((y0 > y1 ? y0 : y1) + R + 1);
  if (ya < fb->cy0) ya = fb->cy0;
  if (yb > fb->cy1) yb = fb->cy1;
  for (int y = ya; y < yb; y++) {
    float py = y + 0.5f, t0 = 0, t1 = 1;
    if (fabsf(dy) > 1e-3f) { /* parameter range whose centreline is within R+1 rows */
      float ta = (py - R - 1 - y0) / dy, tb = (py + R + 1 - y0) / dy;
      t0 = ta < tb ? ta : tb; t1 = ta < tb ? tb : ta;
      if (t0 < 0) t0 = 0;
      if (t1 > 1) t1 = 1;
      if (t0 > t1) { /* only the round caps reach this row */
        t0 = t1 = (py < (y0 < y1 ? y0 : y1)) == (y0 < y1) ? 0 : 1;
      }
    } else if (fabsf(py - y0) > R + 1) continue;
    float xa = x0 + dx * t0, xb = x0 + dx * t1;
    int xs = (int)floorf((xa < xb ? xa : xb) - R - 1), xe = (int)ceilf((xa > xb ? xa : xb) + R + 1);
    if (xs < fb->cx0) xs = fb->cx0;
    if (xe > fb->cx1) xe = fb->cx1;
    uint32_t *row = fb->back + (size_t)y * fb->w;
    for (int x = xs; x < xe; x++) {
      float px = x + 0.5f, t = L2 > 0 ? ((px - x0) * dx + (py - y0) * dy) / L2 : 0;
      if (t < 0) t = 0;
      if (t > 1) t = 1;
      float ex = px - (x0 + dx * t), ey = py - (y0 + dy * t), d = sqrtf(ex * ex + ey * ey);
      float cov = R + 0.5f - d;
      if (cov <= 0) continue;
      int a = cov >= 1 ? alpha : (int)(cov * alpha);
      row[x] = mix(row[x], c, a);
    }
  }
}

void disc_aa(fb_t *fb, float cx, float cy, float r, uint32_t c, int alpha) { line_aa(fb, cx, cy, cx, cy, r * 2, c, alpha); }

void vgrad(fb_t *fb, int y0, int y1, uint32_t top, uint32_t bottom) {
  uint32_t t0 = prof_on ? us_now() : 0;
  for (int y = y0; y < y1; y++) {
    int yy = y + fb->oy;
    if (yy < fb->cy0 || yy >= fb->cy1) continue;
    uint32_t c = mix(top, bottom, (y - y0) * 255 / (y1 - y0 > 0 ? y1 - y0 : 1));
    uint32_t *p = fb->back + (size_t)yy * fb->w;
    for (int x = fb->cx0; x < fb->cx1; x++) p[x] = c;
  }
  if (prof_on) prof_other += us_now() - t0;
}

void circle(fb_t *fb, int cx, int cy, int r, uint32_t c, int a) { rrect(fb, cx - r, cy - r, r * 2, r * 2, r, c, a); }

void glow_line(fb_t *fb, int x0, int x1, int y, uint32_t c, int a) {
  for (int k = -6; k <= 6; k++) {
    int al = a * (7 - (k < 0 ? -k : k)) / 7;
    al = al * al / 255;
    rect_a(fb, x0, y + k, x1 - x0, 1, c, al);
  }
}

/* ------------------------------------------------------------------ fonts */

static struct { stbtt_fontinfo info; unsigned char *data; int ok; } fonts[16];
/* fallback fonts (slots 4..15): symbols, scripts and emoji the UI fonts lack */
static int nfall;

void font_fallback(const char *path) {
  if (4 + nfall >= 16) return;
  if (font_load(4 + nfall, path) == 0) nfall++;
}

static int font_for(int slot, int ch) {
  if (ch < 0x250 || stbtt_FindGlyphIndex(&fonts[slot].info, ch)) return slot;
  for (int i = 0; i < nfall; i++)
    if (stbtt_FindGlyphIndex(&fonts[4 + i].info, ch)) return 4 + i;
  return slot;
}

int font_has(int ch) {
  if (stbtt_FindGlyphIndex(&fonts[0].info, ch)) return 1;
  for (int i = 0; i < nfall; i++) if (stbtt_FindGlyphIndex(&fonts[4 + i].info, ch)) return 1;
  return 0;
}
typedef struct glyph_s { int slot, size, ch, w, h, xo, yo, adv; unsigned char *bm; } glyph_t;

/* Fonts are mapped, not read: the 6.4 MB of faces (4.6 MB of it CJK) cost no
 * startup read and no private memory; only the glyphs drawn are paged in, and
 * those pages stay clean, so under memory pressure the kernel just drops them. */
int font_load(int slot, const char *path) {
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0) return -1;
  off_t n = lseek(fd, 0, SEEK_END);
  void *m = n > 0 ? mmap(0, (size_t)n, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
  close(fd);
  if (m == MAP_FAILED) return -1;
  fonts[slot].data = m;
  fonts[slot].ok = stbtt_InitFont(&fonts[slot].info, fonts[slot].data, stbtt_GetFontOffsetForIndex(fonts[slot].data, 0));
  return fonts[slot].ok ? 0 : -2;
}

/* A sequence cut short (a translated string truncated mid-letter) must not
 * step over the terminating NUL: each continuation byte is checked first. */
static int utf8_next(const char **s) {
  const unsigned char *p = (const unsigned char *)*s;
  int c = *p++, n = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
  if (n) {
    c &= n == 3 ? 7 : n == 2 ? 15 : 31;
    for (int i = 0; i < n; i++) {
      if ((p[0] & 0xc0) != 0x80) { c = 0xfffd; break; } /* also stops at the NUL */
      c = c << 6 | (*p++ & 63);
    }
  }
  *s = (const char *)p;
  return c;
}

/* ---------------------------------------------------- Arabic and Hebrew
 * Strings with right-to-left letters are shaped (Arabic letters take their
 * joined forms from Presentation Forms-B, lam-alef becomes one ligature) and
 * each right-to-left run is laid out in visual order, marks kept on their base. */
static const unsigned short AR_FORMS[] = { /* 0x0621..0x064A: isolated form, 0 = none */
    0xFE80, 0xFE81, 0xFE83, 0xFE85, 0xFE87, 0xFE89, 0xFE8D, 0xFE8F, 0xFE93, 0xFE95, 0xFE99, 0xFE9D, 0xFEA1, 0xFEA5,
    0xFEA9, 0xFEAB, 0xFEAD, 0xFEAF, 0xFEB1, 0xFEB5, 0xFEB9, 0xFEBD, 0xFEC1, 0xFEC5, 0xFEC9, 0xFECD, 0, 0, 0, 0, 0,
    0 /* tatweel */, 0xFED1, 0xFED5, 0xFED9, 0xFEDD, 0xFEE1, 0xFEE5, 0xFEE9, 0xFEED, 0xFEEF, 0xFEF1};
/* joining: 0 none, 1 right only (iso/final), 2 dual (all four forms), 3 tatweel */
static int ar_join(int c) {
  if (c == 0x640) return 3;
  if (c < 0x621 || c > 0x64A || !AR_FORMS[c - 0x621]) return 0;
  switch (c) {
    case 0x621: return 0;
    case 0x622: case 0x623: case 0x624: case 0x625: case 0x627: case 0x629:
    case 0x62F: case 0x630: case 0x631: case 0x632: case 0x648: case 0x649: return 1;
  }
  return 2;
}
static int is_mark(int c) { return (c >= 0x64B && c <= 0x65F) || c == 0x670 || (c >= 0x591 && c <= 0x5C7); }
static int is_rtl(int c) { return (c >= 0x590 && c <= 0x8FF) || (c >= 0xFB1D && c <= 0xFEFC); }

static int bidi_visual(const int *in, int n, int *out, int cap);
static int shape_visual(const char *s, int *out, int cap) {
  int cp[512], n = 0;
  while (*s && n < 512) cp[n++] = utf8_next(&s);
  int sh[512], m = 0;
  for (int i = 0; i < n && m < 512; i++) {
    int c = cp[i], j = ar_join(c);
    if (!j || j == 3) { sh[m++] = c; continue; }
    int p = i - 1, q = i + 1;
    while (p >= 0 && is_mark(cp[p])) p--;
    while (q < n && is_mark(cp[q])) q++;
    int pj = p >= 0 ? ar_join(cp[p]) : 0;
    int prev = pj == 2 || pj == 3;
    if (c == 0x644 && q < n && (cp[q] == 0x622 || cp[q] == 0x623 || cp[q] == 0x625 || cp[q] == 0x627)) {
      int base = cp[q] == 0x622 ? 0xFEF5 : cp[q] == 0x623 ? 0xFEF7 : cp[q] == 0x625 ? 0xFEF9 : 0xFEFB;
      sh[m++] = base + prev; /* lam-alef ligature, then skip the alef */
      for (int k = i + 1; k < q; k++) if (m < 512) sh[m++] = cp[k];
      i = q;
      continue;
    }
    int nj = q < n ? ar_join(cp[q]) : 0;
    int next = j == 2 && nj != 0;
    int f = AR_FORMS[c - 0x621];
    sh[m++] = prev && next ? f + 3 : prev ? f + 1 : next ? f + 2 : f;
  }
  return bidi_visual(sh, m, out, cap);
}

/* ------------------------------------------------ bidirectional order
 * A compact form of the Unicode Bidi Algorithm for one line: the paragraph
 * takes the direction of its first strong letter; numbers (with their signs,
 * separators and %) stay left-to-right; spaces and punctuation take the
 * direction around them, or the paragraph's; runs are reversed level by
 * level (L2) and brackets mirror in right-to-left runs. Marks travel with
 * their base letter. */
enum { BD_L, BD_R, BD_EN, BD_N };
static int bd_class(int c) {
  if (c == 0x200E) return BD_L; /* LRM / RLM: invisible direction marks */
  if (c == 0x200F) return BD_R;
  if (is_rtl(c)) return (c >= 0x660 && c <= 0x669) || (c >= 0x6F0 && c <= 0x6F9) ? BD_EN : BD_R;
  if (c >= '0' && c <= '9') return BD_EN;
  if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= 0xC0 && c < 0x590 && c != 0xD7 && c != 0xF7)) return BD_L;
  if (c < 0x80 || (c >= 0x2000 && c <= 0x2BFF) || c == 0xB7 || c == 0xA0 || c == 0xD7 || c == 0xF7 || c == 0xAB || c == 0xBB ||
      c == 0xB0 || c == 0x60C || c == 0x61B || c == 0x61F)
    return BD_N;
  return BD_L; /* CJK, emoji, symbols from other scripts: strong left-to-right */
}
static int bd_numsep(int c) { return c == '.' || c == ',' || c == ':' || c == '/' || c == '+' || c == '-' || c == '%' || c == 0x2212; }
static int bd_mirror(int c) {
  switch (c) {
    case '(': return ')'; case ')': return '(';
    case '[': return ']'; case ']': return '[';
    case '{': return '}'; case '}': return '{';
    case '<': return '>'; case '>': return '<';
    case 0xAB: return 0xBB; case 0xBB: return 0xAB;
    case 0x2039: return 0x203A; case 0x203A: return 0x2039;
  }
  return c;
}

int text_is_rtl(const char *s) {
  while (*s) {
    int k = bd_class(utf8_next(&s));
    if (k == BD_R) return 1;
    if (k == BD_L) return 0;
  }
  return 0;
}

static int bidi_force_rtl; /* Arabic interface: a line with any Arabic reads right to left */
static int bidi_visual(const int *in, int n, int *out, int cap) {
  if (n > 512) n = 512;
  signed char cls[512], lev[512];
  int base = -1;
  for (int i = 0; i < n; i++) {
    cls[i] = is_mark(in[i]) ? (i ? cls[i - 1] : BD_N) : bd_class(in[i]);
    if (base < 0 && (cls[i] == BD_L || cls[i] == BD_R)) base = cls[i] == BD_R;
  }
  if (base < 0) base = 0;
  if (bidi_force_rtl) base = 1;
  /* separators and signs inside or next to a number belong to it */
  for (int i = 0; i < n; i++) {
    if (cls[i] != BD_N || !bd_numsep(in[i])) continue;
    int before = i && cls[i - 1] == BD_EN, after = i + 1 < n && cls[i + 1] == BD_EN;
    if ((before && after) || ((in[i] == '%') && before) || ((in[i] == '+' || in[i] == '-' || in[i] == 0x2212) && after && !before))
      cls[i] = BD_EN;
  }
  /* W7: a number after left-to-right letters is just left-to-right */
  for (int i = 0, last = base ? BD_R : BD_L; i < n; i++) {
    if (cls[i] == BD_L || cls[i] == BD_R) last = cls[i];
    else if (cls[i] == BD_EN && last == BD_L) cls[i] = BD_L;
  }
  /* N1/N2: neutrals between two of the same direction take it (numbers count as R), else the paragraph's */
  for (int i = 0; i < n;) {
    if (cls[i] != BD_N) { i++; continue; }
    int e = i;
    while (e < n && cls[e] == BD_N) e++;
    int a = i ? (cls[i - 1] == BD_L ? BD_L : BD_R) : (base ? BD_R : BD_L);
    int b = e < n ? (cls[e] == BD_L ? BD_L : BD_R) : (base ? BD_R : BD_L);
    int d = a == b ? a : (base ? BD_R : BD_L);
    for (int k = i; k < e; k++) cls[k] = d;
    i = e;
  }
  int maxl = 0, minodd = 99;
  for (int i = 0; i < n; i++) {
    int l = base ? (cls[i] == BD_R ? 1 : 2) : (cls[i] == BD_L ? 0 : cls[i] == BD_R ? 1 : 2);
    /* trailing spaces sit at the paragraph level */
    lev[i] = l;
    if (l > maxl) maxl = l;
    if ((l & 1) && l < minodd) minodd = l;
  }
  for (int i = n - 1; i >= 0 && in[i] == ' '; i--) lev[i] = base;
  if (minodd == 99) minodd = maxl ? 1 : 1;
  /* L2 on clusters: a base letter and its marks move together */
  int cl[512], ncl = 0;
  for (int i = 0; i < n; i++) if (!is_mark(in[i]) || !i) cl[ncl++] = i;
  for (int L = maxl; L >= minodd && L > 0; L--) {
    for (int a = 0; a < ncl;) {
      if (lev[cl[a]] < L) { a++; continue; }
      int b = a;
      while (b < ncl && lev[cl[b]] >= L) b++;
      for (int x = a, y = b - 1; x < y; x++, y--) { int t = cl[x]; cl[x] = cl[y]; cl[y] = t; }
      a = b;
    }
  }
  int k = 0;
  for (int c = 0; c < ncl; c++) {
    int i = cl[c], e = i + 1;
    while (e < n && is_mark(in[e])) e++;
    int ch = in[i];
    if (ch == 0x200E || ch == 0x200F) continue;
    if (lev[i] & 1) ch = bd_mirror(ch);
    if (k < cap) out[k++] = ch;
    for (int x = i + 1; x < e && k < cap; x++) out[k++] = in[x];
  }
  return k;
}

static int has_rtl(const char *s) {
  for (const unsigned char *p = (const unsigned char *)s; *p; p++)
    if ((*p >= 0xD6 && *p <= 0xDF) || (*p == 0xEF && (p[1] == 0xAC || p[1] == 0xAD || p[1] == 0xBB || p[1] == 0xBA))) return 1;
  return 0;
}

static glyph_t *glyph(int slot, float px, int ch);
int text_width(int slot, float px, const char *s) {
  if (gfx_tr) s = gfx_tr(s);
  return text_width_raw(slot, px, s);
}
int text_width_raw(int slot, float px, const char *s) {
  if (!fonts[slot].ok) return 0;
  int w = 0;
  if (has_rtl(s)) {
    int v[512], n = shape_visual(s, v, 512);
    for (int i = 0; i < n; i++) { glyph_t *g = glyph(slot, px, v[i]); if (g) w += g->adv; }
    return w;
  }
  while (*s) {
    glyph_t *g = glyph(slot, px, utf8_next(&s));
    if (g) w += g->adv;
  }
  return w;
}

/* glyph cache: rasterize each (font,size,codepoint) once */
#define GCACHE 2048
static glyph_t gcache[GCACHE];

static glyph_t *glyph(int slot, float px, int ch) {
  int size = (int)(px * 4);
  unsigned hsh = ((unsigned)ch * 2654435761u ^ (unsigned)size * 40503u ^ (unsigned)slot * 977u) % GCACHE;
  for (int k = 0; k < 8; k++) {
    glyph_t *g = &gcache[(hsh + k) % GCACHE];
    if (g->bm && g->slot == slot && g->size == size && g->ch == ch) return g;
    if (!g->bm || k == 7) {
      if (g->bm) free(g->bm);
      int fs = font_for(slot, ch);
      stbtt_fontinfo *fi = &fonts[fs].info;
      /* Arabic designs sit small at the same pixel height: match Roboto's weight */
      float pxx = fs != slot && ((ch >= 0x600 && ch <= 0x6FF) || (ch >= 0xFB50 && ch <= 0xFEFC)) ? px * 1.3f : px;
      float sc = stbtt_ScaleForPixelHeight(fi, pxx);
      unsigned char *bm = stbtt_GetCodepointBitmap(fi, sc, sc, ch, &g->w, &g->h, &g->xo, &g->yo);
      /* enlarged, the Arabic letters rise above the Latin ones: settle them a little so
       * a label sits in the middle of its button like an English one does */
      if (pxx != px) g->yo += (int)(px * 0.08f + 0.5f);
      int adv, lsb;
      stbtt_GetCodepointHMetrics(fi, ch, &adv, &lsb);
      g->adv = (int)(adv * sc + 0.5f);
      g->bm = bm ? bm : calloc(1, 1);
      if (!bm) g->w = g->h = 0;
      g->slot = slot; g->size = size; g->ch = ch;
      return g;
    }
  }
  return 0;
}

int font_ascent(int slot, float px) {
  if (!fonts[slot].ok) return 0;
  int asc, desc, gap;
  stbtt_GetFontVMetrics(&fonts[slot].info, &asc, &desc, &gap);
  return (int)(asc * stbtt_ScaleForPixelHeight(&fonts[slot].info, px));
}

static int text_(fb_t *fb, int slot, float px, int x, int y, const char *s, uint32_t c, int alpha);
const char *(*gfx_tr)(const char *);
static int text_m(fb_t *fb, int slot, float px, int x, int y, const char *s, uint32_t c, int alpha) {
  if (!fb->mirror) return text_(fb, slot, px, x, y, s, c, alpha);
  /* right-to-left layout: the run ends where a left-to-right one would start */
  int w = text_width_raw(slot, px, s);
  bidi_force_rtl = 1;
  text_(fb, slot, px, fb->w - x - w - 2 * fb->ox, y, s, c, alpha);
  bidi_force_rtl = 0;
  return x + w;
}
int text_raw(fb_t *fb, int slot, float px, int x, int y, const char *s, uint32_t c, int alpha) {
  if (!prof_on) return text_m(fb, slot, px, x, y, s, c, alpha);
  uint32_t t0 = us_now();
  int r = text_m(fb, slot, px, x, y, s, c, alpha);
  prof_text += us_now() - t0;
  return r;
}
int text(fb_t *fb, int slot, float px, int x, int y, const char *s, uint32_t c, int alpha) {
  if (gfx_tr) s = gfx_tr(s);
  return text_raw(fb, slot, px, x, y, s, c, alpha);
}
static int text_(fb_t *fb, int slot, float px, int x, int y, const char *s, uint32_t c, int alpha) {
  if (!fonts[slot].ok) return x;
  if (alpha <= 0) return x + text_width_raw(slot, px, s);
  int base = y + font_ascent(slot, px) + fb->oy;
  int pen = x + fb->ox;
  /* a line wholly above or below the clip draws nothing */
  if (y + fb->oy + (int)(px * 1.5f) < fb->cy0 || y + fb->oy - (int)(px * 0.5f) >= fb->cy1) return x + text_width_raw(slot, px, s);
  int vis[512], nv = -1, vi = 0;
  if (has_rtl(s)) nv = shape_visual(s, vis, 512);
  while (nv >= 0 ? vi < nv : *s != 0) {
    int ch = nv >= 0 ? vis[vi++] : utf8_next(&s);
    glyph_t *g = glyph(slot, px, ch);
    if (!g) continue;
    for (int j = 0; j < g->h; j++) {
      int yy = base + g->yo + j;
      if (yy < fb->cy0 || yy >= fb->cy1) continue;
      uint32_t *row = fb->back + (size_t)yy * fb->w;
      const unsigned char *src = g->bm + j * g->w;
      for (int i = 0; i < g->w; i++) {
        int xx = pen + g->xo + i;
        if (xx < fb->cx0 || xx >= fb->cx1 || !src[i]) continue;
        row[xx] = mix(row[xx], c, src[i] * alpha / 255);
      }
    }
    pen += g->adv;
  }
  return pen - fb->ox;
}

void text_center(fb_t *fb, int slot, float px, int y, const char *s, uint32_t c, int alpha) {
  if (gfx_tr) s = gfx_tr(s);
  text_raw(fb, slot, px, (fb->w - text_width_raw(slot, px, s)) / 2, y, s, c, alpha);
}

/* ------------------------------------------------------------ surfaces */

int surf_init(fb_t *s, int w, int h) {
  memset(s, 0, sizeof *s);
  s->fd = -1;
  s->w = s->stride_px = w;
  s->h = h;
  s->back = malloc((size_t)w * h * 4);
  if (!s->back) return -1;
  clip_reset(s);
  return 0;
}

void surf_free(fb_t *s) {
  free(s->back);
  memset(s, 0, sizeof *s);
}

void blit(fb_t *dst, const fb_t *src, int sx, int sy, int dx, int dy, int w, int h) {
  FB_MX(dst, dx, w); /* the picture itself is not flipped: it is already a picture of the screen */
  dx += dst->ox;
  dy += dst->oy;
  /* clip against the source */
  if (sx < 0) { w += sx; dx -= sx; sx = 0; }
  if (sy < 0) { h += sy; dy -= sy; sy = 0; }
  if (sx + w > src->w) w = src->w - sx;
  if (sy + h > src->h) h = src->h - sy;
  /* and the destination clip */
  if (dx < dst->cx0) { int d = dst->cx0 - dx; w -= d; sx += d; dx = dst->cx0; }
  if (dy < dst->cy0) { int d = dst->cy0 - dy; h -= d; sy += d; dy = dst->cy0; }
  if (dx + w > dst->cx1) w = dst->cx1 - dx;
  if (dy + h > dst->cy1) h = dst->cy1 - dy;
  if (w <= 0 || h <= 0) return;
  for (int j = 0; j < h; j++)
    memcpy(dst->back + (size_t)(dy + j) * dst->w + dx, src->back + (size_t)(sy + j) * src->w + sx, (size_t)w * 4);
}

/* horizontal three-stop gradient band (c0 -> c1 -> c2) */
void hgrad3(fb_t *fb, int x, int y, int w, int h, uint32_t c0, uint32_t c1, uint32_t c2, int a) {
  if (w <= 1) return;
  uint32_t row[1024];
  if (w > 1024) w = 1024;
  for (int i = 0; i < w; i++) {
    int t = i * 510 / (w - 1);
    row[i] = t < 255 ? mix(c0, c1, t) : mix(c1, c2, t - 255);
  }
  FB_MX(fb, x, w);
  int X = x + fb->ox, Y = y + fb->oy;
  for (int j = 0; j < h; j++) {
    int yy = Y + j;
    if (yy < fb->cy0 || yy >= fb->cy1) continue;
    uint32_t *p = fb->back + (size_t)yy * fb->w;
    for (int i = 0; i < w; i++) {
      int xx = X + i;
      if (xx < fb->cx0 || xx >= fb->cx1) continue;
      p[xx] = a >= 255 ? row[i] : mix(p[xx], row[i], a);
    }
  }
}

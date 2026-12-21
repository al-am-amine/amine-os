/* The AL-AM-AMINE mark, drawn procedurally (signed-distance strokes, anti-aliased).
 * A hexagonal ring with an open "A" monogram whose cross-bar is a floating
 * diamond. Colour runs blue -> indigo -> cyan across the mark.
 *   t      0..1 draw-on progress (ring traces around, then the A rises, then the diamond)
 *   glow   0..1 halo strength (used for the boot pulse) */
#include "logo.h"

#include <math.h>

typedef struct { float ax, ay, bx, by; } seg_t;

static float seg_dist(float px, float py, const seg_t *s, float *u) {
  float dx = s->bx - s->ax, dy = s->by - s->ay;
  float l2 = dx * dx + dy * dy;
  float h = l2 > 0 ? ((px - s->ax) * dx + (py - s->ay) * dy) / l2 : 0;
  if (h < 0) h = 0;
  if (h > 1) h = 1;
  *u = h;
  float ex = px - s->ax - dx * h, ey = py - s->ay - dy * h;
  return sqrtf(ex * ex + ey * ey);
}

static inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static uint32_t grad(float x) { /* x: -1 (left) .. 1 (right) */
  uint32_t o = rgb(64, 156, 255), p = rgb(112, 122, 255), b = rgb(56, 204, 232);
  if (x < 0) return mix(o, p, (int)((x + 1) * 255));
  return mix(p, b, (int)(x * 255));
}

void logo_draw(fb_t *fb, int cx, int cy, int r, float t, float glow) {
  if (fb->mirror) cx = fb->w - cx; /* symmetric mark: only its place mirrors */
  seg_t hex[6], A[2];
  for (int i = 0; i < 6; i++) { /* pointy-top hexagon, traced clockwise from the top */
    float a0 = -1.5707963f + i * 1.0471976f, a1 = a0 + 1.0471976f;
    hex[i] = (seg_t){cx + r * cosf(a0), cy + r * sinf(a0), cx + r * cosf(a1), cy + r * sinf(a1)};
  }
  A[0] = (seg_t){cx - 0.46f * r, cy + 0.52f * r, cx, cy - 0.56f * r};
  A[1] = (seg_t){cx, cy - 0.56f * r, cx + 0.46f * r, cy + 0.52f * r};
  float w_ring = r * 0.075f, w_a = r * 0.11f;
  float tr = clampf(t / 0.55f, 0, 1);          /* ring trace */
  float ta = clampf((t - 0.40f) / 0.40f, 0, 1); /* A strokes rise from the feet */
  float td = clampf((t - 0.75f) / 0.25f, 0, 1); /* diamond */
  float dcy = cy + 0.14f * r, ds = 0.13f * r * td;

  int pad = (int)(r * 0.45f) + 2;
  int x0 = cx - r - pad, x1 = cx + r + pad, y0 = cy - r - pad, y1 = cy + r + pad;
  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > fb->w) x1 = fb->w;
  if (y1 > fb->h) y1 = fb->h;
  for (int y = y0; y < y1; y++) {
    uint32_t *row = fb->back + (size_t)y * fb->w;
    for (int x = x0; x < x1; x++) {
      float px = x + 0.5f, py = y + 0.5f, u, cov = 0, halo = 0;
      /* ring: segment i visible up to the traced fraction */
      float dr = 1e9f;
      for (int i = 0; i < 6; i++) {
        float d = seg_dist(px, py, &hex[i], &u);
        if ((i + u) / 6.0f <= tr && d < dr) dr = d;
      }
      cov = clampf(w_ring * 0.5f - dr + 0.5f, 0, 1);
      halo = expf(-dr * dr / (2 * (w_ring * 2.2f) * (w_ring * 2.2f))) * 0.55f;
      /* A strokes, drawn from the feet up to the apex */
      for (int i = 0; i < 2; i++) {
        float d = seg_dist(px, py, &A[i], &u);
        float along = i == 0 ? u : 1 - u; /* 0 at the foot */
        if (along <= ta) {
          float c = clampf(w_a * 0.5f - d + 0.5f, 0, 1);
          if (c > cov) cov = c;
          float h = expf(-d * d / (2 * (w_a * 1.6f) * (w_a * 1.6f))) * 0.45f;
          if (h > halo) halo = h;
        }
      }
      /* floating diamond (L1 distance) */
      if (td > 0) {
        float dd = fabsf(px - cx) + fabsf(py - dcy) - ds;
        float c = clampf(-dd + 0.7f, 0, 1);
        if (c > cov) cov = c;
        float h = expf(-(dd > 0 ? dd * dd : 0) / (2 * (ds + 1) * (ds + 1))) * 0.6f * td;
        if (h > halo) halo = h;
      }
      halo *= glow;
      if (cov <= 0.003f && halo <= 0.01f) continue;
      uint32_t col = grad(clampf((px - cx) / (r * 1.0f) + (py - cy) / (r * 3.0f), -1, 1));
      uint32_t d = row[x];
      if (halo > 0.01f) d = mix(d, col, (int)(halo * 120));
      if (cov > 0.003f) d = mix(d, col, (int)(cov * 255));
      row[x] = d;
    }
  }
}

/* The boot backdrop: three soft lights in the brand colours over near-black,
 * ordered-dithered so the dark gradients do not band. Shared by the boot
 * splash and the shell's first screen, which picks up exactly where it ends. */
void logo_backdrop(fb_t *s) {
  /* each light is a Gaussian, exp(-(dx^2+dy^2)k) = exp(-dx^2 k) * exp(-dy^2 k):
   * tabulated per column and per row, so a pixel costs a few multiplies
   * instead of three expf (the screen was 300 ms to paint, now ~25 ms) */
  static float ox[2048], oy[2048], px[2048], py[2048], bx[2048], by[2048];
  if (s->w > 2048 || s->h > 2048) return;
  for (int x = 0; x < s->w; x++) {
    float f = (float)x / s->w;
    ox[x] = expf(-(f - 0.05f) * (f - 0.05f) * 7) * 0.20f;
    px[x] = expf(-(f - 0.95f) * (f - 0.95f) * 6) * 0.20f;
    bx[x] = expf(-(f - 0.30f) * (f - 0.30f) * 6) * 0.22f;
  }
  for (int y = 0; y < s->h; y++) {
    float f = (float)y / s->h;
    oy[y] = expf(-(f - 0.12f) * (f - 0.12f) * 7);
    py[y] = expf(-(f - 0.45f) * (f - 0.45f) * 6);
    by[y] = expf(-(f - 1.0f) * (f - 1.0f) * 6);
  }
  for (int y = 0; y < s->h; y++)
    for (int x = 0; x < s->w; x++) {
      float o = ox[x] * oy[y], p = px[x] * py[y], b = bx[x] * by[y];
      float d = (((x ^ y) & 3) - 1.5f) * 0.5f;
      int R = (int)(3 + 255 * o + 140 * p + 30 * b + d), G = (int)(3 + 120 * o + 70 * p + 110 * b + d),
          B = (int)(6 + 20 * o + 255 * p + 255 * b + d);
      s->back[(size_t)y * s->w + x] = rgb(R < 0 ? 0 : R > 255 ? 255 : R, G < 0 ? 0 : G > 255 ? 255 : G, B < 0 ? 0 : B > 255 ? 255 : B);
    }
}

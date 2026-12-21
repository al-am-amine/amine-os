/* AL-AM-AMINE icon set. Every icon is a short list of primitives in a unit box
 * (-1..1), rendered as anti-aliased signed-distance strokes (round caps), so
 * they stay crisp at any size. Icons are painted into cached surfaces, so the
 * per-pixel cost is paid once. */
#include "icons.h"

#include <math.h>
#include <string.h>

enum { P_SEG, P_RING, P_ARC, P_RBOX, P_DOT, P_FBOX };
typedef struct { int t; float a, b, c, d, e, f; } prim_t;

#define SEG(x0, y0, x1, y1) {P_SEG, x0, y0, x1, y1, 0, 0}
#define RING(x, y, r) {P_RING, x, y, r, 0, 0, 0}
#define ARC(x, y, r, a0, a1) {P_ARC, x, y, r, a0, a1, 0} /* degrees, 0 = right, 90 = down */
#define RBOX(x0, y0, x1, y1, r) {P_RBOX, x0, y0, x1, y1, r, 0}
#define DOT(x, y, r) {P_DOT, x, y, r, 0, 0, 0}
#define FBOX(x0, y0, x1, y1, r) {P_FBOX, x0, y0, x1, y1, r, 0}

static const prim_t I_LOCK[] = {RBOX(-.62f, -.08f, .62f, .78f, .16f), ARC(0, -.18f, .36f, 180, 360),
                                SEG(-.36f, -.18f, -.36f, -.08f), SEG(.36f, -.18f, .36f, -.08f), DOT(0, .3f, .1f),
                                SEG(0, .3f, 0, .48f)};
static const prim_t I_KEYBOARD[] = {RBOX(-.9f, -.52f, .9f, .56f, .16f), DOT(-.54f, -.2f, .07f), DOT(-.18f, -.2f, .07f),
                                    DOT(.18f, -.2f, .07f), DOT(.54f, -.2f, .07f), DOT(-.54f, .06f, .07f),
                                    DOT(-.18f, .06f, .07f), DOT(.18f, .06f, .07f), DOT(.54f, .06f, .07f),
                                    SEG(-.34f, .3f, .34f, .3f)};
static const prim_t I_TERMINAL[] = {RBOX(-.9f, -.72f, .9f, .72f, .18f), SEG(-.52f, -.26f, -.16f, .02f),
                                    SEG(-.16f, .02f, -.52f, .3f), SEG(.04f, .32f, .5f, .32f)};
static const prim_t I_WIFI[] = {DOT(0, .58f, .11f), ARC(0, .58f, .42f, 225, 315), ARC(0, .58f, .78f, 225, 315),
                                ARC(0, .58f, 1.12f, 232, 308)};
static const prim_t I_CHIP[] = {RBOX(-.52f, -.52f, .52f, .52f, .12f), RBOX(-.2f, -.2f, .2f, .2f, .05f),
                                SEG(-.25f, -.52f, -.25f, -.8f), SEG(.25f, -.52f, .25f, -.8f),
                                SEG(-.25f, .52f, -.25f, .8f), SEG(.25f, .52f, .25f, .8f),
                                SEG(-.52f, -.25f, -.8f, -.25f), SEG(-.52f, .25f, -.8f, .25f),
                                SEG(.52f, -.25f, .8f, -.25f), SEG(.52f, .25f, .8f, .25f)};
static const prim_t I_CAMERA[] = {RBOX(-.9f, -.42f, .9f, .7f, .18f), RING(0, .13f, .3f),
                                  SEG(-.34f, -.42f, -.2f, -.66f), SEG(-.2f, -.66f, .2f, -.66f),
                                  SEG(.2f, -.66f, .34f, -.42f), DOT(.6f, -.18f, .06f)};
static const prim_t I_FOLDER[] = {SEG(-.88f, -.58f, -.32f, -.58f), SEG(-.32f, -.58f, -.16f, -.4f),
                                  SEG(-.16f, -.4f, .88f, -.4f), SEG(.88f, -.4f, .88f, .64f),
                                  SEG(.88f, .64f, -.88f, .64f), SEG(-.88f, .64f, -.88f, -.58f),
                                  SEG(-.88f, -.18f, .88f, -.18f)};
static const prim_t I_NOTE[] = {RBOX(-.62f, -.82f, .62f, .82f, .16f), SEG(-.3f, -.38f, .3f, -.38f),
                                SEG(-.3f, -.04f, .3f, -.04f), SEG(-.3f, .3f, .08f, .3f)};
static const prim_t I_GEAR[] = {RING(0, 0, .52f), RING(0, 0, .2f), SEG(0, -.56f, 0, -.84f), SEG(0, .56f, 0, .84f),
                                SEG(-.56f, 0, -.84f, 0), SEG(.56f, 0, .84f, 0), SEG(-.4f, -.4f, -.6f, -.6f),
                                SEG(.4f, .4f, .6f, .6f), SEG(-.4f, .4f, -.6f, .6f), SEG(.4f, -.4f, .6f, -.6f)};
static const prim_t I_INFO[] = {RING(0, 0, .82f), DOT(0, -.38f, .1f), SEG(0, -.06f, 0, .46f)};
static const prim_t I_BACK[] = {SEG(.25f, -.6f, -.35f, 0), SEG(-.35f, 0, .25f, .6f)};
static const prim_t I_SHIELD[] = {SEG(0, -.86f, .72f, -.56f), SEG(.72f, -.56f, .66f, .14f), SEG(.66f, .14f, 0, .86f),
                                  SEG(0, .86f, -.66f, .14f), SEG(-.66f, .14f, -.72f, -.56f),
                                  SEG(-.72f, -.56f, 0, -.86f), SEG(-.3f, 0, -.06f, .26f), SEG(-.06f, .26f, .36f, -.22f)};
static const prim_t I_BT[] = {SEG(-.42f, -.36f, .4f, .38f), SEG(.4f, .38f, 0, .78f), SEG(0, .78f, 0, -.78f),
                              SEG(0, -.78f, .4f, -.38f), SEG(.4f, -.38f, -.42f, .36f)};
static const prim_t I_SUN[] = {RING(0, 0, .34f), SEG(0, -.62f, 0, -.84f), SEG(0, .62f, 0, .84f),
                               SEG(-.62f, 0, -.84f, 0), SEG(.62f, 0, .84f, 0), SEG(-.44f, -.44f, -.6f, -.6f),
                               SEG(.44f, .44f, .6f, .6f), SEG(-.44f, .44f, -.6f, .6f), SEG(.44f, -.44f, .6f, -.6f)};
static const prim_t I_CHECK[] = {SEG(-.6f, .02f, -.16f, .46f), SEG(-.16f, .46f, .64f, -.42f)};
static const prim_t I_PLUS[] = {SEG(0, -.62f, 0, .62f), SEG(-.62f, 0, .62f, 0)};
static const prim_t I_TRASH[] = {SEG(-.72f, -.5f, .72f, -.5f), SEG(-.22f, -.5f, -.16f, -.76f), SEG(-.16f, -.76f, .16f, -.76f),
                                 SEG(.16f, -.76f, .22f, -.5f), SEG(-.54f, -.5f, -.44f, .8f), SEG(-.44f, .8f, .44f, .8f),
                                 SEG(.44f, .8f, .54f, -.5f), SEG(-.14f, -.18f, -.14f, .5f), SEG(.14f, -.18f, .14f, .5f)};
static const prim_t I_HOTSPOT[] = {DOT(0, 0, .16f), ARC(0, 0, .46f, 130, 230), ARC(0, 0, .46f, -50, 50),
                                   ARC(0, 0, .8f, 135, 225), ARC(0, 0, .8f, -45, 45)};
static const prim_t I_POWER[] = {ARC(0, .06f, .66f, -60, 240), SEG(0, -.82f, 0, -.06f)};

static const prim_t I_PHONE[] = {SEG(-.62f, -.7f, -.3f, -.72f), SEG(-.3f, -.72f, -.18f, -.36f), SEG(-.18f, -.36f, -.38f, -.18f),
                                 ARC(.4f, -.9f, 1.05f, 99, 171), SEG(.18f, .38f, .36f, .18f), SEG(.36f, .18f, .72f, .3f),
                                 SEG(.72f, .3f, .7f, .62f), SEG(.7f, .62f, .4f, .78f), ARC(.82f, -.86f, 1.66f, 110, 160)};
static const prim_t I_CHAT[] = {RBOX(-.84f, -.68f, .84f, .42f, .3f), SEG(-.44f, .42f, -.56f, .78f), SEG(-.56f, .78f, -.08f, .42f),
                                DOT(-.36f, -.13f, .09f), DOT(0, -.13f, .09f), DOT(.36f, -.13f, .09f)};
static const prim_t I_MAIL[] = {RBOX(-.86f, -.58f, .86f, .6f, .14f), SEG(-.72f, -.42f, 0, .12f), SEG(0, .12f, .72f, -.42f)};
static const prim_t I_MUSIC[] = {SEG(-.2f, .5f, -.2f, -.66f), SEG(-.2f, -.66f, .58f, -.8f), SEG(.58f, -.8f, .58f, .36f),
                                 DOT(-.44f, .54f, .27f), DOT(.34f, .4f, .27f)};
static const prim_t I_BAG[] = {SEG(-.66f, -.3f, .66f, -.3f), SEG(.66f, -.3f, .74f, .8f), SEG(.74f, .8f, -.74f, .8f),
                               SEG(-.74f, .8f, -.66f, -.3f), ARC(0, -.3f, .34f, 180, 360), SEG(-.34f, -.3f, -.34f, -.12f),
                               SEG(.34f, -.3f, .34f, -.12f)};

static const prim_t I_SHIFT[] = {SEG(0, -.8f, -.78f, .04f), SEG(-.78f, .04f, -.36f, .04f), SEG(-.36f, .04f, -.36f, .72f),
                                 SEG(-.36f, .72f, .36f, .72f), SEG(.36f, .72f, .36f, .04f), SEG(.36f, .04f, .78f, .04f),
                                 SEG(.78f, .04f, 0, -.8f)};
static const prim_t I_DEL[] = {SEG(-.92f, 0, -.44f, -.58f), SEG(-.44f, -.58f, .86f, -.58f), SEG(.86f, -.58f, .86f, .58f),
                               SEG(.86f, .58f, -.44f, .58f), SEG(-.44f, .58f, -.92f, 0), SEG(-.06f, -.24f, .44f, .24f),
                               SEG(.44f, -.24f, -.06f, .24f)};
static const prim_t I_ENTER[] = {SEG(.74f, -.7f, .74f, .16f), SEG(.74f, .16f, -.68f, .16f), SEG(-.68f, .16f, -.28f, -.26f),
                                 SEG(-.68f, .16f, -.28f, .58f)};

static const struct { const prim_t *p; int n; } SET[IC_COUNT] = {
#define E(a) {a, sizeof a / sizeof a[0]}
    [IC_LOCK] = E(I_LOCK),       [IC_KEYBOARD] = E(I_KEYBOARD), [IC_TERMINAL] = E(I_TERMINAL),
    [IC_WIFI] = E(I_WIFI),       [IC_CHIP] = E(I_CHIP),         [IC_CAMERA] = E(I_CAMERA),
    [IC_FOLDER] = E(I_FOLDER),   [IC_NOTE] = E(I_NOTE),         [IC_GEAR] = E(I_GEAR),
    [IC_INFO] = E(I_INFO),       [IC_BACK] = E(I_BACK),         [IC_SHIELD] = E(I_SHIELD),
    [IC_BLUETOOTH] = E(I_BT),    [IC_SUN] = E(I_SUN),           [IC_CHECK] = E(I_CHECK),
    [IC_PLUS] = E(I_PLUS),       [IC_TRASH] = E(I_TRASH),       [IC_HOTSPOT] = E(I_HOTSPOT),
    [IC_POWER] = E(I_POWER),     [IC_PHONE] = E(I_PHONE),       [IC_CHAT] = E(I_CHAT),
    [IC_MAIL] = E(I_MAIL),       [IC_MUSIC] = E(I_MUSIC),       [IC_BAG] = E(I_BAG),
    [IC_SHIFT] = E(I_SHIFT),     [IC_DEL] = E(I_DEL),           [IC_ENTER] = E(I_ENTER),
#undef E
};

int icon_for(const char *n) {
  static const struct { const char *name; int id; } map[] = {
      {"Vault", IC_LOCK},  {"Keyboard", IC_KEYBOARD}, {"Terminal", IC_TERMINAL}, {"Network", IC_WIFI},
      {"System", IC_CHIP}, {"Camera", IC_CAMERA},     {"Files", IC_FOLDER},      {"Note", IC_NOTE},
      {"Settings", IC_GEAR}, {"About", IC_INFO}, {"Symbols", IC_CHAT},      {"Security", IC_SHIELD}, {"Audio", IC_MUSIC}, {"Kali", IC_SHIELD}};
  for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
    if (!strcmp(map[i].name, n)) return map[i].id;
  return IC_NONE;
}

static inline float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static float d_seg(float px, float py, float ax, float ay, float bx, float by) {
  float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy;
  float h = l2 > 0 ? clampf(((px - ax) * dx + (py - ay) * dy) / l2, 0, 1) : 0;
  float ex = px - ax - dx * h, ey = py - ay - dy * h;
  return sqrtf(ex * ex + ey * ey);
}

/* signed distance to a rounded box (negative inside) */
static float sd_rbox(float px, float py, const prim_t *p, float s) {
  float cx = (p->a + p->c) * .5f * s, cy = (p->b + p->d) * .5f * s;
  float hx = (p->c - p->a) * .5f * s, hy = (p->d - p->b) * .5f * s, r = p->e * s;
  float qx = fabsf(px - cx) - hx + r, qy = fabsf(py - cy) - hy + r;
  float ox = qx > 0 ? qx : 0, oy = qy > 0 ? qy : 0;
  float in = qx > qy ? qx : qy;
  return sqrtf(ox * ox + oy * oy) + (in < 0 ? in : 0) - r;
}

/* stroke distance (>= 0) or, for filled shapes, signed distance */
static float prim_d(const prim_t *p, float px, float py, float s, int *filled) {
  *filled = 0;
  switch (p->t) {
    case P_SEG: return d_seg(px, py, p->a * s, p->b * s, p->c * s, p->d * s);
    case P_RING: {
      float dx = px - p->a * s, dy = py - p->b * s;
      return fabsf(sqrtf(dx * dx + dy * dy) - p->c * s);
    }
    case P_ARC: {
      float dx = px - p->a * s, dy = py - p->b * s, r = p->c * s;
      float ang = atan2f(dy, dx) * 57.29578f;
      float a0 = p->d, a1 = p->e;
      while (ang < a0) ang += 360;
      while (ang > a0 + 360) ang -= 360;
      if (ang <= a1) return fabsf(sqrtf(dx * dx + dy * dy) - r);
      /* outside the sweep: distance to the nearer end point (round cap) */
      float e0x = p->a * s + r * cosf(a0 / 57.29578f), e0y = p->b * s + r * sinf(a0 / 57.29578f);
      float e1x = p->a * s + r * cosf(a1 / 57.29578f), e1y = p->b * s + r * sinf(a1 / 57.29578f);
      float d0 = sqrtf((px - e0x) * (px - e0x) + (py - e0y) * (py - e0y));
      float d1 = sqrtf((px - e1x) * (px - e1x) + (py - e1y) * (py - e1y));
      return d0 < d1 ? d0 : d1;
    }
    case P_RBOX: return fabsf(sd_rbox(px, py, p, s));
    case P_DOT: {
      *filled = 1;
      float dx = px - p->a * s, dy = py - p->b * s;
      return sqrtf(dx * dx + dy * dy) - p->c * s;
    }
    case P_FBOX: *filled = 1; return sd_rbox(px, py, p, s);
  }
  return 1e9f;
}

void icon_draw(fb_t *fb, int id, int cx, int cy, int size, uint32_t c, int alpha) {
  if (id <= IC_NONE || id >= IC_COUNT || !SET[id].p) return;
  /* right-to-left: the icon moves to its mirrored place; only arrows turn round */
  int flip = 0;
  if (fb->mirror) { cx = fb->w - cx - 2 * fb->ox; flip = id == IC_BACK; }
  float s = size * 0.5f, w = size / 13.0f; /* stroke width scales with the icon */
  if (w < 1.6f) w = 1.6f;
  int x0 = cx - (int)s - 3, x1 = cx + (int)s + 3, y0 = cy - (int)s - 3, y1 = cy + (int)s + 3;
  int bx0 = fb->cx0 - fb->ox, bx1 = fb->cx1 - fb->ox, by0 = fb->cy0 - fb->oy, by1 = fb->cy1 - fb->oy;
  if (x0 < bx0) x0 = bx0;
  if (y0 < by0) y0 = by0;
  if (x1 > bx1) x1 = bx1;
  if (y1 > by1) y1 = by1;
  for (int y = y0; y < y1; y++) {
    uint32_t *row = fb->back + (size_t)(y + fb->oy) * fb->w;
    for (int x = x0; x < x1; x++) {
      float px = x + 0.5f - cx, py = y + 0.5f - cy, cov = 0;
      if (flip) px = -px;
      for (int i = 0; i < SET[id].n; i++) {
        int filled;
        float d = prim_d(&SET[id].p[i], px, py, s, &filled);
        float k = filled ? clampf(0.5f - d, 0, 1) : clampf(w * 0.5f - d + 0.5f, 0, 1);
        if (k > cov) cov = k;
        if (cov >= 1) break;
      }
      if (cov > 0.004f) row[x + fb->ox] = mix(row[x + fb->ox], c, (int)(cov * alpha));
    }
  }
}

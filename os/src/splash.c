/* AL-AM-AMINE boot screen (runs from the ramdisk until the shell takes over).
 *   0.0-0.9 s  light particles spiral into the centre
 *   0.2-1.3 s  the mark traces itself: ring, the A rising, the diamond
 *   1.1-2.1 s  "AL-AM-AMINE" arrives letter by letter, underline sweeps open
 *   then       the mark breathes and a light runs along the bottom until the shell starts
 * Heavy pixels are computed once (backdrop, final mark), so frames stay cheap. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gfx.h"
#include "logo.h"

static float clamp01(float t) { return t < 0 ? 0 : t > 1 ? 1 : t; }
static float ease(float t) { t = clamp01(t); return 1 - (1 - t) * (1 - t) * (1 - t); }

#define NP 70
static struct { float a, r0, sp, size; int c; } P[NP];

int main(int argc, char **argv) {
  fb_t fb;
  if (fb_open(&fb)) return 1;
  font_load(0, "/res/fonts/Roboto-Light.ttf");
  font_load(1, "/res/fonts/DroidSansMono.ttf");
  fb_backlight(150);
  /* layout tuned for ~900px tall; centre the group on taller panels */
  const int VO = fb.h > 900 ? (fb.h - 900) / 2 : 0;
  const int W = fb.w, CX = W / 2, CY = 320 + VO, LR = 86;
  const uint32_t ORANGE = rgb(64, 156, 255), PURPLE = rgb(112, 122, 255), BLUE = rgb(56, 204, 232);

  fb_t bg, mark_dim, mark_glow;
  surf_init(&bg, W, fb.h);
  logo_backdrop(&bg);
  int MS = (LR + 44) * 2; /* final mark cached at two glow levels for the breathing pulse */
  surf_init(&mark_dim, MS, MS);
  surf_init(&mark_glow, MS, MS);
  for (int i = 0; i < MS * MS; i++) mark_dim.back[i] = mark_glow.back[i] = 0;
  int cached = 0;

  srand(7);
  for (int i = 0; i < NP; i++) {
    P[i].a = (float)i / NP * 6.2832f + (rand() % 100) / 100.0f;
    P[i].r0 = 260 + rand() % 200;
    P[i].sp = 0.7f + (rand() % 60) / 100.0f;
    P[i].size = 1 + rand() % 3;
    P[i].c = i % 3;
  }
  const char *name = "AL-AM-AMINE";
  const int NL = strlen(name);
  const float FS = 46;
  int name_w = text_width(0, FS, name), nx = (W - name_w) / 2, ny = 470 + VO;

  uint64_t t0 = now_ms();
  for (;;) {
    float t = (now_ms() - t0) / 1000.0f;
    blit(&fb, &bg, 0, 0, 0, 0, W, fb.h);

    /* particles spiralling in, fading as they arrive */
    if (t < 1.1f) {
      for (int i = 0; i < NP; i++) {
        float k = ease(t / (0.9f * P[i].sp));
        float r = P[i].r0 * (1 - k) + LR * 0.9f * k, a = P[i].a + k * 2.4f;
        int x = CX + (int)(cosf(a) * r), y = CY + (int)(sinf(a) * r);
        uint32_t c = P[i].c == 0 ? ORANGE : P[i].c == 1 ? PURPLE : BLUE;
        int al = (int)(220 * (1 - clamp01((t - 0.7f) / 0.4f)));
        if (al > 0) circle(&fb, x, y, (int)P[i].size + 1, c, al);
      }
    }

    /* the mark: traced live, then cached and only cross-faded for the pulse */
    float lt = clamp01((t - 0.2f) / 1.1f);
    if (lt < 1) logo_draw(&fb, CX, CY, LR, lt, 0.6f + 0.4f * lt);
    else {
      if (!cached) {
        logo_draw(&mark_dim, MS / 2, MS / 2, LR, 1, 0.55f);
        logo_draw(&mark_glow, MS / 2, MS / 2, LR, 1, 1.0f);
        cached = 1;
      }
      float pulse = 0.5f + 0.5f * sinf((t - 1.3f) * 2.4f);
      int pa = (int)(pulse * 255);
      for (int y = 0; y < MS; y++) {
        uint32_t *d = fb.back + (size_t)(CY - MS / 2 + y) * W + (CX - MS / 2);
        const uint32_t *a = mark_dim.back + (size_t)y * MS, *b = mark_glow.back + (size_t)y * MS;
        for (int x = 0; x < MS; x++) {
          uint32_t s = pa ? mix(a[x], b[x], pa) : a[x];
          if (s & 0xffffff) { /* additive-looking light over the backdrop */
            uint32_t o = d[x];
            int r = (o & 255) + (s & 255), g = (o >> 8 & 255) + (s >> 8 & 255), bb = (o >> 16 & 255) + (s >> 16 & 255);
            d[x] = 0xff000000u | (r > 255 ? 255 : r) | (g > 255 ? 255 : g) << 8 | (bb > 255 ? 255 : bb) << 16;
          }
        }
      }
    }

    /* name, letter by letter */
    for (int i = 0; i < NL; i++) {
      float k = ease((t - 1.1f - i * 0.06f) / 0.45f);
      if (k <= 0) break;
      char pre[16], ch[2] = {name[i], 0};
      memcpy(pre, name, i);
      pre[i] = 0;
      int x = nx + text_width(0, FS, pre);
      uint32_t c = mix(rgb(250, 248, 255), i < 3 ? ORANGE : i < 7 ? PURPLE : BLUE, (int)(90 * (1 - k)));
      text(&fb, 0, FS, x, ny + (int)(18 * (1 - k)), ch, c, (int)(255 * k));
    }
    float u = ease((t - 1.6f) / 0.7f);
    if (u > 0) {
      int lw = (int)(name_w * u);
      hgrad3(&fb, CX - lw / 2, ny + 66, lw > 1 ? lw : 1, 2, ORANGE, PURPLE, BLUE, 255);
    }
    float g = ease((t - 2.0f) / 0.6f);
    if (g > 0) text_center(&fb, 1, 14, ny + 84, "personal system  \xc2\xb7  secure  \xc2\xb7  yours", rgb(138, 132, 160), (int)(255 * g));

    /* boot activity: a light travelling along a hairline */
    if (t > 2.2f) {
      int bw = W - 160, by = 720 + VO;
      rect_a(&fb, 80, by, bw, 1, rgb(52, 62, 80), 255);
      float ph = fmodf((t - 2.2f) * 0.7f, 1.0f);
      int hx = 80 + (int)(ph * (bw + 120)) - 60;
      for (int k = -60; k <= 60; k++) {
        int x = hx + k;
        if (x < 80 || x >= 80 + bw) continue;
        int a = (int)(255 * (1 - fabsf((float)k) / 60.0f));
        rect_a(&fb, x, by - 1, 1, 3, k < 0 ? mix(ORANGE, PURPLE, 255 + k * 4) : mix(PURPLE, BLUE, k * 4), a);
      }
    }

    fb_present(&fb);
    static int shot;
    if (argc > 1 && t > 3.0f && !shot) {
      shot = 1;
      FILE *o = fopen(argv[1], "wb");
      if (o) { fwrite(fb.back, 4, (size_t)fb.w * fb.h, o); fclose(o); }
    }
    if (argc > 1 && t > 3.2f) break;          /* "alm-splash FILE": dump a frame, exit */
    if (argc == 1 && t > 3.6f) {              /* intro done: hand off to the launcher */
      char *av[] = { (char *)"/alm-shell", 0 };
      execv("/alm-shell", av);                /* if it is absent, keep pulsing */
    }
    if (t > 2.8f) usleep(16000);             /* steady state: ~30 fps is plenty for the pulse */
  }
  return 0;
}

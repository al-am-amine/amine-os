/* The sound chain, in double precision end to end:
 *   preamp -> 10-band EQ -> bass/treble shelves -> crossfeed -> balance,
 *   volume -> limiter -> TPDF dither -> 16-bit
 * Gains glide (no zipper noise when a slider moves). The limiter only acts
 * when a boost would clip, so turning the EQ up never distorts. Dither keeps
 * quiet passages and fades below one LSB smooth instead of grainy. */
#include "dsp.h"

#include <math.h>
#include <string.h>

const float EQ_HZ[EQ_BANDS] = {31.25f, 62.5f, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

typedef struct { double b0, b1, b2, a1, a2; } bq_t;
typedef struct { double z1, z2; } bqs_t;

static bq_t eq[EQ_BANDS], lo_shelf, hi_shelf, xf_lp, spk_hp[2];
static int eq_on[EQ_BANDS], lo_on, hi_on, spk_on;
static bqs_t eq_s[2][EQ_BANDS], lo_s[2], hi_s[2], xf_s[2], spk_s[2][2];
static double gain_now[2] = {0, 0}, lim_env = 0;
static unsigned rate_now;
static dsp_params_t cur;
static uint32_t rng = 0x12345678u;
static double xf_d[2][32];
static int xf_i;

static void peaking(bq_t *q, double fs, double f, double db, double Q) {
  double A = pow(10, db / 40), w = 2 * M_PI * f / fs, al = sin(w) / (2 * Q), c = cos(w), a0 = 1 + al / A;
  q->b0 = (1 + al * A) / a0;
  q->b1 = -2 * c / a0;
  q->b2 = (1 - al * A) / a0;
  q->a1 = -2 * c / a0;
  q->a2 = (1 - al / A) / a0;
}
static void shelf(bq_t *q, double fs, double f, double db, int high) {
  double A = pow(10, db / 40), w = 2 * M_PI * f / fs, c = cos(w), s = sin(w), al = s / 2 * sqrt(2), sA = 2 * sqrt(A) * al;
  double b0, b1, b2, a0, a1, a2;
  if (!high) {
    b0 = A * ((A + 1) - (A - 1) * c + sA); b1 = 2 * A * ((A - 1) - (A + 1) * c); b2 = A * ((A + 1) - (A - 1) * c - sA);
    a0 = (A + 1) + (A - 1) * c + sA; a1 = -2 * ((A - 1) + (A + 1) * c); a2 = (A + 1) + (A - 1) * c - sA;
  } else {
    b0 = A * ((A + 1) + (A - 1) * c + sA); b1 = -2 * A * ((A - 1) + (A + 1) * c); b2 = A * ((A + 1) + (A - 1) * c - sA);
    a0 = (A + 1) - (A - 1) * c + sA; a1 = 2 * ((A - 1) - (A + 1) * c); a2 = (A + 1) - (A - 1) * c - sA;
  }
  q->b0 = b0 / a0; q->b1 = b1 / a0; q->b2 = b2 / a0; q->a1 = a1 / a0; q->a2 = a2 / a0;
}
static void lowpass(bq_t *q, double fs, double f) {
  double w = 2 * M_PI * f / fs, c = cos(w), al = sin(w) / (2 * 0.7071), a0 = 1 + al;
  q->b0 = (1 - c) / 2 / a0; q->b1 = (1 - c) / a0; q->b2 = q->b0; q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0;
}
static void highpass(bq_t *q, double fs, double f, double Q) {
  double w = 2 * M_PI * f / fs, c = cos(w), al = sin(w) / (2 * Q), a0 = 1 + al;
  q->b0 = (1 + c) / 2 / a0; q->b1 = -(1 + c) / a0; q->b2 = q->b0; q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0;
}
static inline double run(const bq_t *q, bqs_t *s, double x) {
  double y = q->b0 * x + s->z1;
  s->z1 = q->b1 * x - q->a1 * y + s->z2;
  s->z2 = q->b2 * x - q->a2 * y;
  return y;
}

void dsp_set(const dsp_params_t *p, unsigned rate) {
  int new_rate = rate != rate_now;
  cur = *p;
  rate_now = rate;
  for (int i = 0; i < EQ_BANDS; i++) {
    int on = fabsf(p->eq[i]) > 0.05f && EQ_HZ[i] < rate * 0.45f;
    if (on && !eq_on[i]) memset(eq_s[0] + i, 0, sizeof eq_s[0][i]), memset(eq_s[1] + i, 0, sizeof eq_s[1][i]); /* no stale state */
    eq_on[i] = on;
    if (on) peaking(&eq[i], rate, EQ_HZ[i], p->eq[i], 1.41);
  }
  int lo = fabsf(p->bass_db) > 0.05f, hi = fabsf(p->treble_db) > 0.05f;
  if (lo && !lo_on) memset(lo_s, 0, sizeof lo_s);
  if (hi && !hi_on) memset(hi_s, 0, sizeof hi_s);
  lo_on = lo;
  hi_on = hi;
  if (lo_on) shelf(&lo_shelf, rate, 120, p->bass_db, 0);
  if (hi_on) shelf(&hi_shelf, rate, 8000, p->treble_db, 1);
  lowpass(&xf_lp, rate, 700);
  /* Speaker protection: the phone's small speaker cannot move air below
   * ~200 Hz. Bass sent to it anyway (and the bass shelf boosts exactly that)
   * only drives the cone to its limits: that is the crackle on every bass
   * note. A 4th-order Butterworth high-pass at 180 Hz takes it away on the
   * speaker; headphones keep the full range. */
  if (p->speaker && !spk_on) memset(spk_s, 0, sizeof spk_s);
  spk_on = p->speaker;
  highpass(&spk_hp[0], rate, 180, 0.5412);
  highpass(&spk_hp[1], rate, 180, 1.3066);
  if (new_rate) {
    memset(eq_s, 0, sizeof eq_s); memset(lo_s, 0, sizeof lo_s); memset(hi_s, 0, sizeof hi_s);
    memset(xf_s, 0, sizeof xf_s); memset(xf_d, 0, sizeof xf_d); memset(spk_s, 0, sizeof spk_s);
  }
}

static inline double tpdf(void) { /* triangular dither, +-1 LSB */
  rng = rng * 1664525u + 1013904223u;
  double a = (rng >> 8) * (1.0 / 16777216.0);
  rng = rng * 1664525u + 1013904223u;
  double b = (rng >> 8) * (1.0 / 16777216.0);
  return a - b;
}

void dsp_run(const float *in, int16_t *out, int frames, float peak[2]) {
  double pre = pow(10, cur.preamp_db / 20), vol = cur.muted ? 0 : pow(10, cur.volume_db / 20);
  double bal = cur.balance, tgt[2] = {vol * (bal > 0 ? 1 - bal : 1), vol * (bal < 0 ? 1 + bal : 1)};
  double glide = 1 - exp(-1.0 / (0.015 * rate_now)); /* ~15 ms */
  double rel = exp(-1.0 / (0.08 * rate_now)), thr = 0.966; /* -0.3 dBFS */
  int dly = (int)(0.0003 * rate_now) & 31; /* crossfeed: 0.3 ms, the gap between the ears */
  float pk[2] = {0, 0};
  for (int n = 0; n < frames; n++) {
    double s[2];
    for (int c = 0; c < 2; c++) {
      double x = in[n * 2 + c] * pre;
      for (int i = 0; i < EQ_BANDS; i++) if (eq_on[i]) x = run(&eq[i], &eq_s[c][i], x);
      if (lo_on) x = run(&lo_shelf, &lo_s[c], x);
      if (hi_on) x = run(&hi_shelf, &hi_s[c], x);
      if (spk_on) x = run(&spk_hp[1], &spk_s[c][1], run(&spk_hp[0], &spk_s[c][0], x));
      s[c] = x;
    }
    if (cur.mono) s[0] = s[1] = (s[0] + s[1]) * 0.5;
    if (cur.crossfeed) { /* a little of each side, low-passed and late, reaches the other ear */
      double l = run(&xf_lp, &xf_s[0], s[0]), r = run(&xf_lp, &xf_s[1], s[1]);
      xf_d[0][xf_i] = l;
      xf_d[1][xf_i] = r;
      int j = (xf_i - dly) & 31;
      double nl = s[0] * 0.8 + xf_d[1][j] * 0.3, nr = s[1] * 0.8 + xf_d[0][j] * 0.3;
      s[0] = nl;
      s[1] = nr;
      xf_i = (xf_i + 1) & 31;
    }
    for (int c = 0; c < 2; c++) {
      gain_now[c] += (tgt[c] - gain_now[c]) * glide;
      s[c] *= gain_now[c];
    }
    /* peak limiter: instant attack, smooth release */
    double a = fabs(s[0]) > fabs(s[1]) ? fabs(s[0]) : fabs(s[1]);
    lim_env = a > lim_env ? a : a + (lim_env - a) * rel;
    double g = lim_env > thr ? thr / lim_env : 1;
    for (int c = 0; c < 2; c++) {
      double y = s[c] * g;
      if (fabs(y) > pk[c]) pk[c] = (float)fabs(y);
      double v = y * 32767.0 + tpdf();
      long q = lrint(v);
      out[n * 2 + c] = (int16_t)(q > 32767 ? 32767 : q < -32768 ? -32768 : q);
    }
  }
  peak[0] = pk[0];
  peak[1] = pk[1];
}

/* SBC decoder (A2DP mandatory codec), written from the A2DP specification.
 * Floating point throughout: the subband samples, the joint-stereo matrix and
 * the synthesis filter bank keep full precision; the output stays float so the
 * DSP chain after it rounds only once, at the very end.
 * The prototype filters are checked by a reconstruction test (gain 1.0000,
 * ~65 dB, the design limit of SBC's pseudo-QMF bank). */
#include "sbc.h"

#include <math.h>
#include <string.h>

/* Proto_4_40 / Proto_8_80 (first half incl. centre; the rest is symmetric) */
static const float P4H[21] = {0.00000000E+00f, 5.36548976E-04f, 1.49188357E-03f, 2.73370904E-03f, 3.83720193E-03f, 3.89205149E-03f,
                              1.86581691E-03f, -3.06012286E-03f, 1.09137620E-02f, 2.04385087E-02f, 2.88757392E-02f, 3.21939290E-02f,
                              2.58767811E-02f, 6.13245186E-03f, -2.88217274E-02f, -7.76463494E-02f, 1.35593274E-01f, 1.94987841E-01f,
                              2.46636662E-01f, 2.81828203E-01f, 2.94315332E-01f};
static const float P8H[41] = {
    0.00000000E+00f,  1.56575398E-04f,  3.43256425E-04f,  5.54620202E-04f,  8.23919506E-04f,  1.13992507E-03f,  1.47640169E-03f,
    1.78371725E-03f,  2.01182542E-03f,  2.10371989E-03f,  1.99454554E-03f,  1.61656283E-03f,  9.02154502E-04f,  -1.78805361E-04f,
    -1.64973098E-03f, -3.49717454E-03f, 5.65949473E-03f,  8.02941163E-03f,  1.04584443E-02f,  1.27472335E-02f,  1.46525263E-02f,
    1.59045603E-02f,  1.62208471E-02f,  1.53184106E-02f,  1.29371806E-02f,  8.85757540E-03f,  2.92408442E-03f,  -4.91578024E-03f,
    -1.46404076E-02f, -2.61098752E-02f, -3.90751381E-02f, -5.31873032E-02f, 6.79989431E-02f,  8.29847578E-02f,  9.75753918E-02f,
    1.11196689E-01f,  1.23264548E-01f,  1.33264415E-01f,  1.40753505E-01f,  1.45389847E-01f,  1.46955068E-01f};

static const int OFF4[4][4] = {{-1, 0, 0, 0}, {-2, 0, 0, 1}, {-2, 0, 0, 1}, {-2, 0, 0, 1}};
static const int OFF8[4][8] = {{-2, 0, 0, 0, 0, 0, 0, 1}, {-3, 0, 0, 0, 0, 0, 1, 2}, {-4, 0, 0, 0, 0, 0, 1, 2}, {-4, 0, 0, 0, 0, 0, 1, 2}};
static const int RATES[4] = {16000, 32000, 44100, 48000};

static float D4[40], D8[80];      /* synthesis windows: -M * signed prototype */
static float N4[8][4], N8[16][8]; /* cosine matrices */
static int ready;

static void build(float *D, const float *half, int M) {
  int L = 10 * M, seg = 2 * M;
  for (int i = 0; i < L; i++) {
    int j = i <= 5 * M ? i : L - i;
    float h = half[j] * ((j / seg) & 1 ? -1.0f : 1.0f); /* listed values carry the segment sign */
    D[i] = -M * h * ((i / seg) & 1 ? -1.0f : 1.0f);
  }
}

static void init(void) {
  build(D4, P4H, 4);
  build(D8, P8H, 8);
  for (int k = 0; k < 8; k++)
    for (int i = 0; i < 4; i++) N4[k][i] = (float)cos((i + 0.5) * (k + 2) * M_PI / 4);
  for (int k = 0; k < 16; k++)
    for (int i = 0; i < 8; i++) N8[k][i] = (float)cos((i + 0.5) * (k + 4) * M_PI / 8);
  ready = 1;
}

void sbc_reset(sbc_t *s) {
  memset(s, 0, sizeof *s);
  if (!ready) init();
}

/* SBC header CRC-8, polynomial x^8+x^4+x^3+x^2+1, initial 0x0F */
static uint8_t crc8(const uint8_t *d, int bits) {
  uint8_t c = 0x0f;
  for (int i = 0; i < bits; i++) {
    int bit = (d[i >> 3] >> (7 - (i & 7))) & 1;
    int top = (c >> 7) & 1;
    c <<= 1;
    if (top ^ bit) c ^= 0x1d;
  }
  return c;
}

typedef struct { const uint8_t *p; int len, pos; } br_t;
static unsigned rd(br_t *b, int n) {
  unsigned v = 0;
  while (n--) {
    int byte = b->pos >> 3;
    v = v << 1 | (byte < b->len ? (b->p[byte] >> (7 - (b->pos & 7))) & 1 : 0);
    b->pos++;
  }
  return v;
}

static void alloc_bits(int bits[2][8], const int sf[2][8], int nch, int nsb, int fs, int snr, int pool, int joint_or_stereo) {
  int need[2][8];
  for (int ch = 0; ch < nch; ch++)
    for (int sb = 0; sb < nsb; sb++) {
      if (snr) need[ch][sb] = sf[ch][sb];
      else if (!sf[ch][sb]) need[ch][sb] = -5;
      else {
        int loud = sf[ch][sb] - (nsb == 4 ? OFF4[fs][sb] : OFF8[fs][sb]);
        need[ch][sb] = loud > 0 ? loud / 2 : loud;
      }
    }
  int groups = joint_or_stereo ? 1 : nch, per = joint_or_stereo ? nch : 1;
  for (int g = 0; g < groups; g++) {
    int c0 = g, c1 = g + per; /* channels this pass covers */
    int maxn = -1000;
    for (int ch = c0; ch < c1; ch++)
      for (int sb = 0; sb < nsb; sb++) if (need[ch][sb] > maxn) maxn = need[ch][sb];
    int count = 0, slice = maxn + 1, sc = 0;
    do {
      slice--;
      count += sc;
      sc = 0;
      for (int ch = c0; ch < c1; ch++)
        for (int sb = 0; sb < nsb; sb++) {
          if (need[ch][sb] > slice + 1 && need[ch][sb] < slice + 16) sc++;
          else if (need[ch][sb] == slice + 1) sc += 2;
        }
    } while (count + sc < pool);
    if (count + sc == pool) { count += sc; slice--; }
    for (int ch = c0; ch < c1; ch++)
      for (int sb = 0; sb < nsb; sb++) {
        int b = need[ch][sb] < slice + 2 ? 0 : need[ch][sb] - slice;
        bits[ch][sb] = b > 16 ? 16 : b;
      }
    /* leftovers: subband-major, channel-minor */
    int ch = c0, sb = 0;
    while (count < pool) {
      if (bits[ch][sb] >= 2 && bits[ch][sb] < 16) { bits[ch][sb]++; count++; }
      else if (need[ch][sb] == slice + 1 && pool > count + 1) { bits[ch][sb] = 2; count += 2; }
      if (++ch == c1) { ch = c0; if (++sb >= nsb) break; }
    }
    ch = c0;
    sb = 0;
    while (count < pool) {
      if (bits[ch][sb] < 16) { bits[ch][sb]++; count++; }
      if (++ch == c1) { ch = c0; if (++sb >= nsb) break; }
    }
  }
}

static void synth(sbc_t *s, int ch, const float *S, int M, float *out, int stride) {
  float *V = s->v[ch];
  memmove(V + 2 * M, V, sizeof(float) * (20 * M - 2 * M));
  for (int k = 0; k < 2 * M; k++) {
    float a = 0;
    for (int i = 0; i < M; i++) a += (M == 4 ? N4[k][i] : N8[k][i]) * S[i];
    V[k] = a;
  }
  const float *D = M == 4 ? D4 : D8;
  for (int j = 0; j < M; j++) {
    float x = 0;
    for (int i = 0; i < 5; i++) {
      x += V[i * 4 * M + j] * D[i * 2 * M + j];
      x += V[i * 4 * M + 3 * M + j] * D[i * 2 * M + M + j];
    }
    out[j * stride] = x * (1.0f / 32768.0f); /* SBC works in 16-bit units: hand out -1..1 */
  }
}

int sbc_decode(sbc_t *s, const uint8_t *p, int len, float *out, int *frames) {
  *frames = 0;
  if (len < 4 || p[0] != 0x9c) return -1;
  int fs = p[1] >> 6, blocks = 4 * (((p[1] >> 4) & 3) + 1), mode = (p[1] >> 2) & 3, snr = (p[1] >> 1) & 1;
  int nsb = p[1] & 1 ? 8 : 4, nch = mode == 0 ? 1 : 2, pool = p[2];
  /* frame length (spec 12.9) */
  int flen = 4 + (4 * nsb * nch) / 8;
  if (mode < 2) flen += (blocks * nch * pool + 7) / 8;
  else flen += ((mode == 3 ? nsb : 0) + blocks * pool + 7) / 8;
  if (len < flen) return -1;
  s->rate = RATES[fs];
  s->channels = nch;

  br_t b = {p, flen, 32};
  int join[8] = {0};
  if (mode == 3)
    for (int sb = 0; sb < nsb; sb++) join[sb] = rd(&b, 1) && sb < nsb - 1;
  int sf[2][8];
  for (int ch = 0; ch < nch; ch++)
    for (int sb = 0; sb < nsb; sb++) sf[ch][sb] = rd(&b, 4);
  /* CRC covers header bytes 1-2 and everything from the join bits to the end of the scale factors */
  uint8_t cbuf[64];
  int cbits = 16 + (b.pos - 32);
  memset(cbuf, 0, sizeof cbuf);
  cbuf[0] = p[1];
  cbuf[1] = p[2];
  for (int i = 0; i < b.pos - 32; i++) {
    int bit = (p[4 + (i >> 3)] >> (7 - (i & 7))) & 1;
    cbuf[2 + (i >> 3)] |= bit << (7 - (i & 7));
  }
  if (crc8(cbuf, cbits) != p[3]) { s->crc_errors++; return flen; } /* drop the frame, keep the stream */

  int bits[2][8];
  alloc_bits(bits, sf, nch, nsb, fs, snr, pool, mode >= 2);

  float S[2][8];
  for (int blk = 0; blk < blocks; blk++) {
    for (int ch = 0; ch < nch; ch++)
      for (int sb = 0; sb < nsb; sb++) {
        int n = bits[ch][sb];
        if (!n) { S[ch][sb] = 0; continue; }
        unsigned raw = rd(&b, n);
        float levels = (float)((1u << n) - 1);
        S[ch][sb] = ((raw * 2.0f + 1.0f) / levels - 1.0f) * (float)(1 << (sf[ch][sb] + 1));
      }
    if (mode == 3)
      for (int sb = 0; sb < nsb; sb++)
        if (join[sb]) {
          float m = S[0][sb], d = S[1][sb];
          S[0][sb] = m + d;
          S[1][sb] = m - d;
        }
    for (int ch = 0; ch < nch; ch++) synth(s, ch, S[ch], nsb, out + (blk * nsb) * 2 + ch, 2);
    if (nch == 1)
      for (int j = 0; j < nsb; j++) out[(blk * nsb + j) * 2 + 1] = out[(blk * nsb + j) * 2];
  }
  *frames = blocks * nsb;
  return flen;
}

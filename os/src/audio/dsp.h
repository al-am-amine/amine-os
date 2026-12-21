#pragma once
#include <stdint.h>

#define EQ_BANDS 10
extern const float EQ_HZ[EQ_BANDS];

typedef struct {
  float volume_db;        /* -80..0, digital master */
  float preamp_db;        /* -12..+12 */
  float eq[EQ_BANDS];     /* -12..+12 dB */
  float bass_db, treble_db; /* shelves at 120 Hz / 8 kHz, -12..+12 */
  float balance;          /* -1 left .. +1 right */
  int crossfeed, mono, muted;
  int speaker;            /* the built-in speaker plays: protect it (set by the engine, not the user) */
} dsp_params_t;

void dsp_set(const dsp_params_t *p, unsigned rate);
void dsp_run(const float *in, int16_t *out, int frames, float peak[2]);

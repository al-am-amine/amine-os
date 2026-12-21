#pragma once
#include <stdint.h>

typedef struct {
  float v[2][160]; /* synthesis history per channel */
  int rate, channels;
  unsigned crc_errors;
} sbc_t;

void sbc_reset(sbc_t *s);
/* decodes one frame into interleaved stereo float (-1..1). Returns the bytes
 * consumed (frame length) or -1 if p does not start with a whole frame; sets
 * *frames to the stereo frames written (up to 128). */
int sbc_decode(sbc_t *s, const uint8_t *p, int len, float *out, int *frames);

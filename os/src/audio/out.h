#pragma once
#include <stdint.h>

#define PERIOD 960 /* the VBC FIFO wants multiples of 160 frames */
#define NPERIODS 4

typedef struct { int fd; unsigned rate, buffer, xruns; } pcm_t;

int pcm_open(pcm_t *o, unsigned rate);
int pcm_write(pcm_t *o, const int16_t *s, unsigned frames);
void pcm_close(pcm_t *o);

int mix_set(const char *name, int v);
int mix_range(const char *name, int *lo, int *hi);
int jack_plugged(void);
void out_route(int to_jack, int level); /* level 0..100 of the analog stage */
void out_level(int to_jack, int level); /* the analog volume only, no path switching */

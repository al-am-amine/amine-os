#pragma once

/* decoded audio: interleaved stereo float -1..1 */
typedef void (*a2dp_sink_fn)(const float *pcm, int frames, int rate);

void a2dp_run(a2dp_sink_fn fn); /* never returns: run it on its own thread */
void a2dp_enable(int on);
int a2dp_streaming(void);
unsigned a2dp_lost(void); /* media packets that never arrived (RTP sequence gaps) */
const char *a2dp_peer(void);
void a2dp_codec(char *out, int cap);

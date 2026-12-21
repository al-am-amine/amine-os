#pragma once

typedef void (*net_sink_fn)(const float *pcm, int frames, int rate);

void net_run(net_sink_fn fn); /* never returns */
void net_enable(int on);
void net_pin(const char *ip); /* only this sender (empty: any private address) */
int net_streaming(void);
const char *net_sender(void);
void net_format(char *out, int cap);

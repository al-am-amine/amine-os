#pragma once
#include <stdint.h>

/* Kernel power states on this Android 3.0 kernel (earlysuspend + wakelocks).
 *
 * "mem" asks for early suspend: the panel, the touch controller, the
 * accelerometer and the memory clock power down, and the SoC itself suspends
 * as soon as no wakelock is held (never while USB is connected). "on" brings
 * everything back; the panel takes ~0.5 s to re-initialise. */
void pw_init(void);           /* state "on", starts the framebuffer handshake thread */
void pw_sleep(void);          /* request early suspend */
void pw_wake(void);           /* request "on" and wait (<= 1.5 s) until the panel may be drawn */
int  pw_asleep(void);         /* 1 between pw_sleep and pw_wake */
void pw_hold(const char *name, int on); /* a named userspace wakelock */
uint64_t boot_ms(void);       /* milliseconds since boot, counting time spent suspended */
int  pw_deep_pct(void);        /* share of the time since boot spent fully suspended */
void pw_battery(int cap, int charging); /* feed each battery reading; unplugging starts a count */
int  pw_discharge(int cap, int *used, uint64_t *for_ms, int *asleep_pct); /* 0 while on a charger */

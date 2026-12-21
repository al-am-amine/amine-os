#pragma once
#include "ui.h"

typedef struct {
  const char *name, *sub;
  uint32_t tint;
  void (*draw)(void);
  void (*enter)(void);
  void (*leave)(void);
  int (*back)(void); /* optional: return 1 if the app handled Back itself */
  uint32_t tint2;    /* second gradient stop of the icon */
} app_t;

void apps_init(void);
const app_t **app_list(int *n);
void app_push(const app_t *a);
void app_pop(void);
void app_home(void);
void app_header(const char *title);
rect_t app_body(void);
int read_int(const char *path, int def);
int read_str(const char *path, char *out, int cap);

void net_autostart(void);
void net_set_mode(int mode); /* 0 off, 1 client, 2 hotspot */
int  net_mode(void);
int  net_link(void);
#include "wifi.h"
int  net_networks(wifi_net_t *v, int max);
void net_join(const char *ssid, const char *key);
void net_rescan(void);
void net_go_online(void);
const char *net_state(void);
int  net_ap_clients(void);
const char *net_message(void);
extern const app_t APP_VAULT, APP_SETTINGS, APP_TERM, APP_KBD, APP_NET, APP_FILES, APP_SYMS, APP_AUDIO, APP_KALI;
void term_run(const char *cmd, int run); /* open the terminal with a Kali command */
int  term_busy(void); /* a command is running in the terminal */
void audio_autostart(void);
int  audio_vol_pct(void);         /* current master volume, 0..100 */
int  audio_vol_muted(void);
int  audio_vol_alive(void);       /* is the sound engine answering */
int  audio_vol_step(int up);      /* +/- one notch; 0 if already at the end */
int  audio_vol_mute_toggle(void); /* returns the new muted state */
void audio_vol_save(void);        /* persist volume/mute (call when idle) */
void vault_app_lock(void); /* called when the screen turns off */

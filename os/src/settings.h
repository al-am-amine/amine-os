/* AL-AM-AMINE persistent settings: /data/alm/settings.conf (key=value). */
#pragma once

typedef struct {
  int brightness;   /* 8..255 backlight */
  int screen_off_s; /* idle seconds before the screen turns off */
  int lock_after_s; /* re-lock delay after screen off (0 = immediately) */
  int adb;          /* USB debugging enabled */
  int haptic_anim;  /* reserved: motion level 0..2 */
  int wifi;         /* Wi-Fi on at boot */
  int wifi_mode;    /* 0 = connect to networks, 1 = hotspot */
  int bt;           /* Bluetooth on */
  int bt_visible;   /* discoverable at boot */
  int term_kali;    /* terminal opens Kali when installed */
  int guard;        /* intruder trap: after guard_tries wrong codes, open the decoy */
  int guard_tries;  /* 3, 5 or 10 */
  int usb_lock;     /* no adb while the screen is locked */
  int motion_lock;  /* lock when the phone falls or is snatched (accelerometer) */
  int haptic;       /* vibrate on touches, switches, errors (0/1) */
  int lang;         /* interface language: 0 English, 1 Arabic (right-to-left) */
  char ap_ssid[33], ap_psk[64];
  char alert_to[200]; /* where intrusion alerts go: ntfy/webhook URL, or tg:<bot token>:<chat id> */
} settings_t;

extern settings_t S;
void settings_load(void);
void settings_save(void);

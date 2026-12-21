#pragma once
typedef struct {
  char bssid[20], ssid[33];
  int freq, level, secure;
} wifi_net_t;

int  wifi_request(const char *cmd, char *reply, int cap);
int  wifi_running(void);
int  wifi_on(void);   /* load driver + start wpa_supplicant (blocking, ~2 s) */
void wifi_off(void);
void wifi_dhcp(void); /* blocking up to 20 s */
int  wifi_ip(char *out, int cap);
int  wifi_scan_results(wifi_net_t *v, int max);
int  wifi_connect(const char *ssid, const char *psk);
int  wifi_forget(const char *ssid);
int  wifi_status(char *state, int scap, char *ssid, int icap); /* state: COMPLETED, SCANNING ... */
/* hotspot (AP) mode */
int  wifi_ap_on(const char *ssid, const char *psk); /* 0 ok, -2 bad password, -3 hostapd missing */
void wifi_ap_off(void);
int  wifi_ap_running(void);
int  wifi_ap_clients(void);

/* wpa_supplicant control-socket client + Wi-Fi bring-up for AL-AM-AMINE. */
#include "wifi.h"

#include <dirent.h>
#include <errno.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define DIR_ "/data/misc/wifi/alm"
#define CTL DIR_ "/ctl/wlan0"

int wifi_request(const char *cmd, char *reply, int cap) {
  int s = socket(AF_UNIX, SOCK_DGRAM, 0);
  if (s < 0) return -1;
  struct sockaddr_un me = {.sun_family = AF_UNIX}, to = {.sun_family = AF_UNIX};
  static int seq; /* several threads ask at once: unique name per call */
  snprintf(me.sun_path, sizeof me.sun_path, DIR_ "/c-%d-%d", (int)gettid(), __sync_fetch_and_add(&seq, 1));
  unlink(me.sun_path);
  if (bind(s, (struct sockaddr *)&me, sizeof me) < 0) { close(s); return -1; }
  chown(me.sun_path, 1010, 1010); /* wpa_supplicant runs as wifi and must answer us */
  snprintf(to.sun_path, sizeof to.sun_path, "%s", CTL);
  int rc = -1;
  if (connect(s, (struct sockaddr *)&to, sizeof to) == 0 && send(s, cmd, strlen(cmd), 0) >= 0) {
    for (;;) {
      struct pollfd p = {s, POLLIN, 0};
      if (poll(&p, 1, 4000) <= 0) break;
      int n = recv(s, reply, cap - 1, 0);
      if (n < 0) break;
      reply[n] = 0;
      if (n > 0 && reply[0] == '<') continue; /* unsolicited event */
      rc = 0;
      break;
    }
  }
  close(s);
  unlink(me.sun_path);
  return rc;
}

static int sh(const char *cmd) { return system(cmd); }

/* alive = the daemon answers; a socket file left over from before a reboot is not enough */
int wifi_running(void) {
  char r[16];
  if (access(CTL, F_OK) != 0) return 0;
  return wifi_request("PING", r, sizeof r) == 0 && !strncmp(r, "PONG", 4);
}

int wifi_ap_running(void);
void wifi_ap_off(void);

int wifi_on(void) {
  char r0[16];
  if (wifi_running()) { /* already up (e.g. the shell restarted): just make sure it may scan */
    wifi_request("USE_NETWORK ON", r0, sizeof r0);
    wifi_request("ALLOW_TO_CONNECT YES", r0, sizeof r0);
    return 0;
  }
  /* coming from hotspot mode: the driver holds the AP firmware, unload it */
  char fw[160] = "";
  FILE *pf = fopen("/sys/module/dhd/parameters/firmware_path", "r");
  if (pf) { fgets(fw, sizeof fw, pf); fclose(pf); }
  if (wifi_ap_running() || strstr(fw, "apsta")) wifi_ap_off();
  if (access("/sys/class/net/wlan0", F_OK) != 0)
    sh("insmod /system/lib/modules/dhd.ko \"firmware_path=/system/etc/wifi/bcmdhd_sta.bin "
       "nvram_path=/system/etc/wifi/nvram_net.txt\" 2>/dev/null");
  for (int i = 0; i < 40 && access("/sys/class/net/wlan0", F_OK) != 0; i++) usleep(100000);
  sh("/data/alm/bin/busybox ifconfig wlan0 up");
  mkdir(DIR_, 0770);
  if (access(DIR_ "/wpa.conf", F_OK) != 0) {
    FILE *f = fopen(DIR_ "/wpa.conf", "w");
    if (f) { fputs("ctrl_interface=DIR=" DIR_ "/ctl GROUP=1010\nupdate_config=1\nap_scan=1\n", f); fclose(f); }
  }
  sh("/data/alm/bin/busybox chown -R 1010:1010 " DIR_ "; chmod 0660 " DIR_ "/wpa.conf");
  sh("rm -f " DIR_ "/ctl/wlan0 " DIR_ "/c-*"); /* stale sockets from a previous boot */
  sh("/system/bin/wpa_supplicant -B -Dnl80211 -iwlan0 -c" DIR_ "/wpa.conf -e/data/misc/wifi/entropy.bin");
  for (int i = 0; i < 30 && !wifi_running(); i++) usleep(100000);
  if (!wifi_running()) return -1;
  /* Samsung's wpa_supplicant refuses to scan or join until its framework
   * says so ("Skip scan -> bUseNetwork false"); we are the framework now. */
  char r[16];
  wifi_request("USE_NETWORK ON", r, sizeof r);
  wifi_request("ALLOW_TO_CONNECT YES", r, sizeof r);
  wifi_request("SCAN", r, sizeof r);
  return 0;
}

void wifi_off(void) {
  char r[16];
  wifi_request("TERMINATE", r, sizeof r);
  sh("/data/alm/bin/busybox pkill -f '[d]hcpcd.*wlan0'; /data/alm/bin/busybox ifconfig wlan0 down; rmmod dhd 2>/dev/null");
}

/* DHCP once associated: Android's dhcpcd sets address + route and exports
 * DNS as properties; we mirror DNS into /data/alm/resolv.conf for musl tools. */
void wifi_dhcp(void) {
  /* kill an old client in a call of its own: pkill -f would match this very command line otherwise */
  sh("/data/alm/bin/busybox pkill -f '[d]hcpcd.*wlan0'");
  sh("/system/bin/dhcpcd -AKL -t 20 wlan0 >/dev/null 2>&1; "
     "( echo nameserver $(getprop dhcp.wlan0.dns1); d2=$(getprop dhcp.wlan0.dns2); [ -n \"$d2\" ] && echo nameserver $d2;"
     " echo nameserver 1.1.1.1 ) > /data/alm/resolv.conf; setprop net.dns1 $(getprop dhcp.wlan0.dns1)");
  /* the RTC forgets the time when the battery runs flat: sync it (apt and TLS need a sane clock) */
  sh("[ -L /system/etc/resolv.conf ] || { /data/alm/bin/busybox mount -o remount,rw /system && "
     "/data/alm/bin/busybox ln -sf /data/alm/resolv.conf /system/etc/resolv.conf; "
     "/data/alm/bin/busybox mount -o remount,ro /system; }");
  /* 162.159.200.1 = time.cloudflare.com, so the clock still syncs when DNS is not ready */
  sh("/data/alm/bin/busybox ntpd -n -q -p pool.ntp.org -p 162.159.200.1 >/dev/null 2>&1 && "
     "/data/alm/bin/busybox hwclock -w -u 2>/dev/null");
}

/* asked of the kernel directly: this runs every few seconds, a process each
 * time (fork + exec of busybox) cost far more than the answer */
int wifi_ip(char *out, int cap) {
  out[0] = 0;
  int s = socket(AF_INET, SOCK_DGRAM, 0);
  if (s < 0) return -1;
  struct ifreq r;
  memset(&r, 0, sizeof r);
  snprintf(r.ifr_name, sizeof r.ifr_name, "wlan0");
  if (ioctl(s, SIOCGIFADDR, &r) == 0 && r.ifr_addr.sa_family == AF_INET)
    inet_ntop(AF_INET, &((struct sockaddr_in *)&r.ifr_addr)->sin_addr, out, cap);
  close(s);
  return out[0] ? 0 : -1;
}

/* SCAN_RESULTS: bssid / frequency / signal level / flags / ssid */
int wifi_scan_results(wifi_net_t *v, int max) {
  static char buf[8192];
  if (wifi_request("SCAN_RESULTS", buf, sizeof buf)) return 0;
  int n = 0;
  char *save, *line = strtok_r(buf, "\n", &save);
  line = strtok_r(0, "\n", &save); /* skip header */
  for (; line && n < max; line = strtok_r(0, "\n", &save)) {
    wifi_net_t w = {0};
    char flags[160] = "";
    if (sscanf(line, "%19s\t%d\t%d\t%159[^\t]\t%32[^\n]", w.bssid, &w.freq, &w.level, flags, w.ssid) < 4) continue;
    if (!w.ssid[0]) continue;
    w.secure = strstr(flags, "WPA") || strstr(flags, "WEP");
    int dup = 0;
    for (int i = 0; i < n; i++)
      if (!strcmp(v[i].ssid, w.ssid)) { if (w.level > v[i].level) v[i] = w; dup = 1; break; }
    if (!dup) v[n++] = w;
  }
  for (int i = 1; i < n; i++) /* strongest first */
    for (int j = i; j > 0 && v[j].level > v[j - 1].level; j--) { wifi_net_t t = v[j]; v[j] = v[j - 1]; v[j - 1] = t; }
  return n;
}

static void quote(char *out, int cap, const char *s) {
  int k = 0;
  out[k++] = '"';
  /* wpa_supplicant ends a quoted value at its LAST quote, so quotes inside a password are
   * kept (dropping them made such passwords fail); line breaks would end the command */
  for (; *s && k < cap - 3; s++) if (*s != '\n' && *s != '\r') out[k++] = *s;
  out[k++] = '"';
  out[k] = 0;
}

int wifi_connect(const char *ssid, const char *psk) {
  char r[64], cmd[200], q[100];
  /* reuse a saved network with this SSID if there is one */
  static char list[4096];
  int id = -1;
  if (wifi_request("LIST_NETWORKS", list, sizeof list) == 0) {
    char *save, *line = strtok_r(list, "\n", &save);
    for (line = strtok_r(0, "\n", &save); line; line = strtok_r(0, "\n", &save)) {
      int nid;
      char s[40];
      if (sscanf(line, "%d\t%39[^\t]", &nid, s) == 2 && !strcmp(s, ssid)) { id = nid; break; }
    }
  }
  if (id < 0 || (psk && psk[0])) {
    if (id < 0) {
      if (wifi_request("ADD_NETWORK", r, sizeof r)) return -1;
      id = atoi(r);
    }
    quote(q, sizeof q, ssid);
    snprintf(cmd, sizeof cmd, "SET_NETWORK %d ssid %s", id, q);
    wifi_request(cmd, r, sizeof r);
    if (psk && psk[0]) {
      quote(q, sizeof q, psk);
      snprintf(cmd, sizeof cmd, "SET_NETWORK %d psk %s", id, q);
      wifi_request(cmd, r, sizeof r);
      memset(cmd, 0, sizeof cmd);
      memset(q, 0, sizeof q);
      if (strncmp(r, "OK", 2)) return -2; /* psk rejected (8-63 chars) */
    } else {
      snprintf(cmd, sizeof cmd, "SET_NETWORK %d key_mgmt NONE", id);
      wifi_request(cmd, r, sizeof r);
    }
  }
  snprintf(cmd, sizeof cmd, "SELECT_NETWORK %d", id);
  wifi_request(cmd, r, sizeof r);
  wifi_request("SAVE_CONFIG", r, sizeof r);
  return 0;
}

int wifi_forget(const char *ssid) {
  static char list[4096];
  char r[32], cmd[64];
  if (wifi_request("LIST_NETWORKS", list, sizeof list)) return -1;
  char *save, *line = strtok_r(list, "\n", &save);
  for (line = strtok_r(0, "\n", &save); line; line = strtok_r(0, "\n", &save)) {
    int nid;
    char s[40];
    if (sscanf(line, "%d\t%39[^\t]", &nid, s) == 2 && !strcmp(s, ssid)) {
      snprintf(cmd, sizeof cmd, "REMOVE_NETWORK %d", nid);
      wifi_request(cmd, r, sizeof r);
    }
  }
  return wifi_request("SAVE_CONFIG", r, sizeof r);
}

int wifi_status(char *state, int scap, char *ssid, int icap) {
  static char buf[1024];
  state[0] = ssid[0] = 0;
  if (wifi_request("STATUS", buf, sizeof buf)) return -1;
  char *p = strstr(buf, "wpa_state=");
  if (p) sscanf(p + 10, "%31[^\n]", state);
  p = strstr(buf, "\nssid=");
  if (p) sscanf(p + 6, "%32[^\n]", ssid);
  (void)scap;
  (void)icap;
  return 0;
}

/* ------------------------------------------------------------------ hotspot
 * BCM4330 runs AP mode with the apsta firmware. Samsung's own hostapd speaks
 * this old driver's nl80211 dialect (Alpine's newer one cannot set AP mode);
 * it drops to uid wifi, so its files live in a wifi-owned directory.
 * Android's dnsmasq hands out 192.168.43.x and forwards DNS. If another
 * interface has a default route (mobile data), it is shared with NAT. */
#define APD "/data/misc/wifi/alm-ap"
/* is a process with this name alive? (reads /proc: no child process) */
static int proc_alive(const char *name) {
  DIR *d = opendir("/proc");
  struct dirent *e;
  int found = 0;
  while (d && !found && (e = readdir(d))) {
    if (e->d_name[0] < '1' || e->d_name[0] > '9') continue;
    char p[48], c[32];
    snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
    int f = open(p, O_RDONLY);
    if (f < 0) continue;
    ssize_t n = read(f, c, sizeof c - 1);
    close(f);
    if (n <= 0) continue;
    c[n] = 0;
    if (c[n - 1] == '\n') c[n - 1] = 0;
    found = !strcmp(c, name);
  }
  if (d) closedir(d);
  return found;
}

int wifi_ap_running(void) { return proc_alive("hostapd"); }

static void reload_driver(const char *fw) {
  char cmd[300];
  sh("/data/alm/bin/busybox ifconfig wlan0 down 2>/dev/null; rmmod dhd 2>/dev/null");
  snprintf(cmd, sizeof cmd,
           "insmod /system/lib/modules/dhd.ko \"firmware_path=/system/etc/wifi/%s nvram_path=/system/etc/wifi/nvram_net.txt\"", fw);
  sh(cmd);
  for (int i = 0; i < 40 && access("/sys/class/net/wlan0", F_OK) != 0; i++) usleep(100000);
}

int wifi_ap_on(const char *ssid, const char *psk) {
  if (access("/system/bin/hostapd", X_OK) != 0) return -3;
  if (!psk || strlen(psk) < 8 || strlen(psk) > 63) return -2;
  /* one line each in hostapd.conf: a line break would add settings of its own */
  if (!ssid || !*ssid || strlen(ssid) > 32 || strpbrk(ssid, "\r\n") || strpbrk(psk, "\r\n")) return -2;
  if (wifi_running()) wifi_off();
  wifi_ap_off();
  reload_driver("bcmdhd_apsta.bin");
  mkdir(APD, 0770);
  FILE *f = fopen(APD "/hostapd.conf", "w");
  if (!f) return -1;
  fprintf(f,
          "interface=wlan0\ndriver=nl80211\nctrl_interface=" APD "/ctl\nssid=%s\nhw_mode=g\nchannel=6\nieee80211n=1\n"
          "wmm_enabled=1\nauth_algs=1\nwpa=2\nwpa_key_mgmt=WPA-PSK\nrsn_pairwise=CCMP\nwpa_passphrase=%s\nmax_num_sta=8\n",
          ssid, psk);
  fclose(f);
  sh("/data/alm/bin/busybox chown -R 1010:1010 " APD "; chmod 0660 " APD "/hostapd.conf; chmod 0770 " APD);
  sh("/data/alm/bin/busybox ifconfig wlan0 down; /system/bin/hostapd -B " APD "/hostapd.conf");
  for (int i = 0; i < 30 && !wifi_ap_running(); i++) usleep(100000);
  if (!wifi_ap_running()) return -1;
  sh("/data/alm/bin/busybox ifconfig wlan0 192.168.43.1 netmask 255.255.255.0 up");
  sh("/system/bin/dnsmasq --no-resolv --no-poll --server=1.1.1.1 --server=8.8.8.8 --interface=wlan0 "
     "--bind-interfaces --except-interface=lo --dhcp-range=192.168.43.10,192.168.43.60,24h "
     "--dhcp-leasefile=/data/misc/dhcp/alm-ap.leases --pid-file=/data/misc/dhcp/alm-ap.pid");
  /* share mobile data if present */
  sh("up=$(/data/alm/bin/busybox ip route | /data/alm/bin/busybox awk '/default/ && $5!=\"wlan0\"{print $5;exit}'); "
     "if [ -n \"$up\" ]; then echo 1 > /proc/sys/net/ipv4/ip_forward; "
     "iptables -t nat -C POSTROUTING -s 192.168.43.0/24 -o $up -j MASQUERADE 2>/dev/null || "
     "iptables -t nat -A POSTROUTING -s 192.168.43.0/24 -o $up -j MASQUERADE; fi");
  return 0;
}

void wifi_ap_off(void) {
  sh("/data/alm/bin/busybox pkill hostapd");
  sh("[ -f /data/misc/dhcp/alm-ap.pid ] && kill $(cat /data/misc/dhcp/alm-ap.pid) 2>/dev/null; rm -f /data/misc/dhcp/alm-ap.pid");
  sh("for up in $(/data/alm/bin/busybox ls /sys/class/net); do "
     "iptables -t nat -D POSTROUTING -s 192.168.43.0/24 -o $up -j MASQUERADE 2>/dev/null; done");
  sh("/data/alm/bin/busybox ifconfig wlan0 down 2>/dev/null; rmmod dhd 2>/dev/null");
}

/* hotspot clients = complete ARP entries on wlan0 */
int wifi_ap_clients(void) {
  FILE *f = fopen("/proc/net/arp", "r");
  if (!f) return 0;
  char line[160], ip[48], hw[24], flags[16], mac[24], mask[16], dev[16];
  int n = 0;
  if (fgets(line, sizeof line, f)) /* header */
    while (fgets(line, sizeof line, f))
      if (sscanf(line, "%47s %23s %15s %23s %15s %15s", ip, hw, flags, mac, mask, dev) == 6 && !strcmp(dev, "wlan0") &&
          !strcmp(flags, "0x2"))
        n++;
  fclose(f);
  return n;
}

/* Network: Wi-Fi on/off, scan, connect, DHCP, plus quick network tools.
 * Every slow operation runs on a worker thread; the UI only reads state. */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "apps.h"
#include "i18n.h"
#include "settings.h"
#include "wifi.h"

enum { J_NONE, J_ON, J_OFF, J_SCAN, J_CONNECT, J_TOOL, J_AP };
static int ap_on, ap_clients;
static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int job, started, busy;
static char job_ssid[33], job_psk[64], job_cmd[160];

static wifi_net_t nets[32];
static int nnets;
static char st_state[32], st_ssid[33], st_ip[32], msg[96];
static char out[4096]; /* tool output */
static int on;

/* UI-side state */
static int sel = -1;
static char psk[64];

static void set_msg(const char *s) {
  pthread_mutex_lock(&m);
  snprintf(msg, sizeof msg, "%s", s);
  pthread_mutex_unlock(&m);
}

static void refresh(void) {
  char s[32], id[33], ip[32];
  on = wifi_running();
  if (on && wifi_status(s, sizeof s, id, sizeof id) == 0) {
    wifi_ip(ip, sizeof ip);
    pthread_mutex_lock(&m);
    snprintf(st_state, sizeof st_state, "%s", s);
    snprintf(st_ssid, sizeof st_ssid, "%s", id);
    snprintf(st_ip, sizeof st_ip, "%s", ip);
    pthread_mutex_unlock(&m);
  } else {
    pthread_mutex_lock(&m);
    st_state[0] = st_ssid[0] = st_ip[0] = 0;
    pthread_mutex_unlock(&m);
  }
}

static void run_tool(const char *cmd) {
  char full[256];
  snprintf(full, sizeof full, "%s 2>&1", cmd);
  FILE *p = popen(full, "r");
  pthread_mutex_lock(&m);
  snprintf(out, sizeof out, "$ %s\n", cmd);
  pthread_mutex_unlock(&m);
  if (!p) return;
  char line[256];
  while (fgets(line, sizeof line, p)) {
    pthread_mutex_lock(&m);
    size_t L = strlen(out);
    if (L + strlen(line) >= sizeof out - 1) { memmove(out, out + 1024, L - 1024 + 1); L -= 1024; }
    strcat(out, line);
    pthread_mutex_unlock(&m);
  }
  pclose(p);
}

static void *worker(void *a) {
  (void)a;
  int dhcp_done = 0;
  for (;;) {
    pthread_mutex_lock(&m);
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += U.screen_on ? 3 : 30; /* nobody looks while the screen is off */
    while (job == J_NONE) if (pthread_cond_timedwait(&cv, &m, &ts)) break;
    int j = job;
    char ssid[33], key[64], cmd[160];
    memcpy(ssid, job_ssid, sizeof ssid);
    memcpy(key, job_psk, sizeof key);
    memcpy(cmd, job_cmd, sizeof cmd);
    memset(job_psk, 0, sizeof job_psk);
    job = J_NONE;
    busy = j != J_NONE;
    pthread_mutex_unlock(&m);

    if (j == J_AP) {
      set_msg("Starting hotspot...");
      int rc = wifi_ap_on(S.ap_ssid, S.ap_psk);
      set_msg(rc == -3 ? "Hotspot software is missing on this phone" : rc == -2 ? "Hotspot password: 8+ characters"
              : rc ? "Hotspot failed to start" : "");
    } else if (j == J_ON) {
      set_msg("Starting Wi-Fi...");
      set_msg(wifi_on() == 0 ? "" : "Wi-Fi failed to start");
      char r[16];
      wifi_request("SCAN", r, sizeof r);
    } else if (j == J_OFF) {
      wifi_off();
      if (wifi_ap_running()) wifi_ap_off();
      dhcp_done = 0;
      pthread_mutex_lock(&m);
      nnets = 0;
      pthread_mutex_unlock(&m);
      set_msg("");
    } else if (j == J_SCAN) {
      char r[16];
      wifi_request("SCAN", r, sizeof r);
      sleep(3);
    } else if (j == J_CONNECT) {
      set_msg("Connecting...");
      int rc = wifi_connect(ssid, key);
      memset(key, 0, sizeof key);
      dhcp_done = 0;
      set_msg(rc == -2 ? "Password must be 8-63 characters" : rc ? "Connect failed" : "Authenticating...");
    } else if (j == J_TOOL) {
      run_tool(cmd);
    }
    /* periodic: status, scan list, DHCP after association */
    refresh();
    ap_on = wifi_ap_running();
    ap_clients = ap_on ? wifi_ap_clients() : 0;
    if (wifi_running()) {
      wifi_net_t tmp[32];
      int n = wifi_scan_results(tmp, 32);
      pthread_mutex_lock(&m);
      memcpy(nets, tmp, sizeof tmp);
      nnets = n;
      int completed = !strcmp(st_state, "COMPLETED"), noip = !st_ip[0];
      pthread_mutex_unlock(&m);
      if (completed && noip && !dhcp_done) {
        set_msg("Getting address...");
        wifi_dhcp();
        dhcp_done = 1;
        refresh();
        set_msg(st_ip[0] ? "" : "No address from the router");
      }
      if (!completed) dhcp_done = 0;
    }
    pthread_mutex_lock(&m);
    busy = 0;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

static void post(int j) {
  pthread_mutex_lock(&m);
  job = j;
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&m);
}

/* called once at shell start: bring Wi-Fi up in the background if it was on */
static void ensure_worker(void) {
  if (started) return;
  pthread_t t;
  pthread_create(&t, 0, worker, 0);
  started = 1;
}

/* 0 = off, 1 = connect to networks, 2 = hotspot. Saved, applied in the background. */
void net_set_mode(int mode) {
  ensure_worker();
  S.wifi = mode != 0;
  if (mode) S.wifi_mode = mode == 2;
  settings_save();
  post(mode == 0 ? J_OFF : mode == 1 ? J_ON : J_AP);
}

int net_mode(void) { return ap_on ? 2 : on ? 1 : 0; }
/* helpers for the decoy and other screens */
int net_networks(wifi_net_t *v, int max) {
  pthread_mutex_lock(&m);
  int n = nnets < max ? nnets : max;
  memcpy(v, nets, sizeof v[0] * n);
  pthread_mutex_unlock(&m);
  return n;
}
void net_join(const char *ssid, const char *key) {
  ensure_worker();
  pthread_mutex_lock(&m);
  snprintf(job_ssid, sizeof job_ssid, "%s", ssid);
  snprintf(job_psk, sizeof job_psk, "%s", key ? key : "");
  job = J_CONNECT;
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&m);
}
void net_rescan(void) { ensure_worker(); post(J_SCAN); }
/* bring the Wi-Fi client up without touching the saved mode (hotspot gives no internet) */
void net_go_online(void) {
  ensure_worker();
  if (ap_on || !on) post(J_ON);
}
const char *net_state(void) { return st_state; }

/* for the status bar: 0 nothing, 1 joined a network with an address, 2 hotspot */
int net_link(void) {
  pthread_mutex_lock(&m);
  int r = ap_on ? 2 : on && !strcmp(st_state, "COMPLETED") && st_ip[0] ? 1 : 0;
  pthread_mutex_unlock(&m);
  return r;
}
int net_ap_clients(void) { return ap_clients; }
const char *net_message(void) { return msg; }

void net_autostart(void) {
  ensure_worker();
  if (S.wifi) post(S.wifi_mode ? J_AP : J_ON);
}

static void net_enter(void) {
  if (!started) {
    pthread_t t;
    pthread_create(&t, 0, worker, 0);
    started = 1;
  }
  /* a scan only means something with the radio up; off, it just showed "busy" for 3 s */
  if (wifi_running()) post(J_SCAN);
}

static void net_leave(void) {
  sel = -1;
  memset(psk, 0, sizeof psk);
  U.focus = 0;
}

static int net_back(void) {
  if (sel >= 0) { sel = -1; memset(psk, 0, sizeof psk); U.focus = 0; return 1; }
  return 0;
}

static void bars(int x, int y, int level, uint32_t c) {
  int q = level >= -55 ? 4 : level >= -67 ? 3 : level >= -78 ? 2 : 1;
  for (int i = 0; i < 4; i++) rect(&U.fb, x + i * 6, y + 14 - (i + 1) * 4, 4, (i + 1) * 4, i < q ? c : C_LINE);
}

static void tool(int *y, int x, int w, const char *label, const char *cmd) {
  if (ui_button(ui_id("n-t", (unsigned)(uintptr_t)label), (rect_t){x, *y, w, 42}, label, B_LIST)) {
    pthread_mutex_lock(&m);
    snprintf(job_cmd, sizeof job_cmd, "%s", cmd);
    job = J_TOOL;
    pthread_cond_signal(&cv);
    pthread_mutex_unlock(&m);
  }
}

static void net_draw(void) {
  app_header("Network");
  rect_t view = app_body();
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 800;
  int off = ui_scroll(ui_id("net", 0), view, content_h);
  int W = U.fb.w, y = view.y + 8 - off, y0 = y;

  pthread_mutex_lock(&m);
  char state[32], ssid[33], ip[32], m2[96];
  memcpy(state, st_state, sizeof state);
  memcpy(ssid, st_ssid, sizeof ssid);
  memcpy(ip, st_ip, sizeof ip);
  memcpy(m2, msg, sizeof m2);
  int isbusy = busy, n = nnets;
  wifi_net_t v[32];
  memcpy(v, nets, sizeof v);
  pthread_mutex_unlock(&m);

  /* status card */
  int conn = !strcmp(state, "COMPLETED");
  rrect(&U.fb, 14, y, W - 28, 96, 16, C_CARD, 255);
  char sub[80];
  if (ap_on) {
    text(&U.fb, F_UI, 16, 30, y + 14, "HOTSPOT", C_MUTED, 255);
    text(&U.fb, F_UI, 22, 30, y + 36, S.ap_ssid, C_TEXT, 255);
    snprintf(sub, sizeof sub, tr("192.168.43.1  ·  %d connected"), ap_clients);
    text(&U.fb, F_MONO, 16, 30, y + 66, sub, C_GOOD, 255);
  } else {
    text(&U.fb, F_UI, 16, 30, y + 14, "WI-FI", C_MUTED, 255);
    text(&U.fb, F_UI, 22, 30, y + 36, !on ? "Off" : conn ? ssid : state[0] ? state : "Starting", C_TEXT, 255);
    snprintf(sub, sizeof sub, "%s", ip[0] ? ip : m2[0] ? m2 : on ? tr("not connected") : tr("tap to turn on"));
    text(&U.fb, F_MONO, 16, 30, y + 66, sub, ip[0] ? C_GOOD : C_MUTED, 255);
  }
  /* a switch, not a button that repeats the state the title already shows */
  int live = on || ap_on, want = live;
  if (ui_toggle(ui_id("n-on", 0), W - 28 - 58 - 14, y + 31, &want)) net_set_mode(want ? 1 : 0);
  if (isbusy) { circle(&U.fb, W - 28 - 58 - 34, y + 48, 4 + (int)(U.t / 120 % 3), C_ACC, 200); }
  y += 110;

  if (on) {
    text(&U.fb, F_UI, 15, 22, y, "NETWORKS", C_MUTED, 255);
    if (ui_button(ui_id("n-scan", 0), (rect_t){W - 110, y - 10, 94, 34}, "Scan", B_GHOST)) post(J_SCAN);
    y += 30;
    for (int i = 0; i < n && i < 32; i++) {
      rect_t r = {14, y, W - 28, 56};
      int isconn = conn && !strcmp(v[i].ssid, ssid);
      if (ui_button(ui_id("n-net", i), r, "", B_LIST)) {
        if (isconn) { sel = -1; }
        else { sel = i; memset(psk, 0, sizeof psk); U.focus = v[i].secure ? ui_id("n-psk", 0) : 0; }
      }
      text(&U.fb, F_UI, 20, 30, y + 10, v[i].ssid, isconn ? C_GOOD : C_TEXT, 255);
      char d[128]; /* Arabic letters are 2 bytes: room for the translated line */
      snprintf(d, sizeof d, tr("%s%s  %d dBm  %s"), isconn ? tr("connected  ") : "", v[i].secure ? tr("secured") : tr("open"), v[i].level,
               v[i].freq > 4000 ? "5 GHz" : "2.4 GHz");
      text(&U.fb, F_UI, 15, 30, y + 34, d, C_MUTED, 255);
      bars(W - 56, y + 20, v[i].level, isconn ? C_GOOD : C_BLUE);
      y += 60;
      if (sel == i) {
        if (v[i].secure) {
          ui_field(ui_id("n-psk", 0), (rect_t){14, y, W - 28, 48}, psk, sizeof psk, "Password", 1);
          y += 56;
        }
        int bw = (W - 28 - 8) / 2;
        if (ui_button(ui_id("n-go", 0), (rect_t){14, y, bw, 46}, "Connect", B_ACCENT) || U.kb_enter) {
          pthread_mutex_lock(&m);
          snprintf(job_ssid, sizeof job_ssid, "%s", v[i].ssid);
          snprintf(job_psk, sizeof job_psk, "%s", psk);
          job = J_CONNECT;
          pthread_cond_signal(&cv);
          pthread_mutex_unlock(&m);
          memset(psk, 0, sizeof psk);
          sel = -1;
          U.focus = 0;
        }
        if (ui_button(ui_id("n-fg", 0), (rect_t){14 + bw + 8, y, bw, 46}, "Forget", B_NORMAL)) {
          wifi_forget(v[i].ssid);
          sel = -1;
        }
        y += 56;
      }
    }
    if (!n) { text(&U.fb, F_UI, 17, 22, y, "Searching...", C_MUTED, 255); y += 30; ui_wake(500); }
  }

  /* tools */
  y += 10;
  text(&U.fb, F_UI, 15, 22, y, "TOOLS", C_MUTED, 255);
  y += 26;
  int tw = (W - 28 - 8) / 2, yy = y;
  tool(&yy, 14, tw, "Ping 1.1.1.1", "/data/alm/bin/busybox ping -c 4 -W 2 1.1.1.1");
  tool(&yy, 14 + tw + 8, tw, "Ping gateway", "/data/alm/bin/busybox ping -c 4 -W 2 $(/data/alm/bin/busybox ip route | /data/alm/bin/busybox awk '/default/{print $3;exit}')");
  yy += 48;
  tool(&yy, 14, tw, "DNS lookup", "/data/alm/bin/busybox nslookup example.com $(/data/alm/bin/busybox awk '/nameserver/{print $2;exit}' /data/alm/resolv.conf)");
  tool(&yy, 14 + tw + 8, tw, "Interfaces", "/data/alm/bin/busybox ip -br addr");
  yy += 48;
  tool(&yy, 14, tw, "Routes", "/data/alm/bin/busybox ip route");
  tool(&yy, 14 + tw + 8, tw, "Open ports", "/data/alm/bin/busybox netstat -tuln");
  yy += 48;
  tool(&yy, 14, tw, "Neighbours", "/data/alm/bin/busybox ip neigh");
  tool(&yy, 14 + tw + 8, tw, "Traffic", "/data/alm/bin/busybox cat /proc/net/dev");
  y = yy + 52;

  pthread_mutex_lock(&m);
  char o[4096];
  memcpy(o, out, sizeof o);
  pthread_mutex_unlock(&m);
  if (o[0]) {
    int h = 0;
    for (char *p = o; *p; p++) h += *p == '\n';
    int bh = h * 17 + 20;
    rrect(&U.fb, 14, y, W - 28, bh, 12, rgb(8, 8, 14), 255);
    int ly = y + 10;
    char *save, *line = strtok_r(o, "\n", &save);
    for (; line; line = strtok_r(0, "\n", &save)) {
      text(&U.fb, F_MONO, 14, 24, ly, line, line[0] == '$' ? C_ACC : C_TEXT, 255);
      ly += 17;
    }
    y += bh + 10;
    if (isbusy) ui_wake(200);
  }
  content_h = y - y0 + off * 0 + 20;
  static uint64_t tick;
  (void)tick;
  ui_wake(isbusy ? 200 : 1000); /* follow worker updates */
}

const app_t APP_NET = {"Network", "wi-fi · ping · tools", 0, net_draw, net_enter, net_leave, net_back, 0};

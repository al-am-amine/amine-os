/* AL-AM-AMINE: Kali — the Kali Linux tool centre.
 * Status of the Kali root, what the phone's hardware lets the tools do, and a
 * catalogue of tools by category: a tap runs an installed tool in the
 * terminal, or installs a missing one (alm-setup checks the free space first).
 * Everything here is file checks (access/statvfs/sysfs): no process, no wait. */
#include "apps.h"
#include "i18n.h"
#include "icons.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/statvfs.h>
#include <sys/stat.h>


typedef struct {
  const char *name, *desc, *bin, *pkg, *cmd;
  int run; /* 1: run as is; 0: type it and wait for an argument */
} tool_t;
typedef struct {
  const char *title, *pack, *note;
  const tool_t *t;
  int n;
} cat_t;

#define T(...) {__VA_ARGS__}
static const tool_t T_RECON[] = {
    T("nmap", "ports, services, OS: scan a host", "nmap", "nmap", "nmap -F -sV ", 0),
    T("Network sweep", "every device on this Wi-Fi", "nmap", "nmap",
      "nmap -sn $(ip -4 route | awk '/src/{print $1; exit}')", 1),
    T("arp-scan", "fast ARP sweep of the local network", "arp-scan", "arp-scan", "arp-scan -I wlan0 --localnet", 1),
    T("netdiscover", "passive ARP watch (q quits)", "netdiscover", "netdiscover", "netdiscover -i wlan0 -p", 1),
    T("masscan", "very fast port scanner", "masscan", "masscan", "masscan --rate 500 -p1-1000 ", 0),
    T("whois", "who owns a domain or IP", "whois", "whois", "whois ", 0),
    T("dig", "DNS records of a domain", "dig", "dnsutils", "dig +short ", 0),
    T("mtr", "live route + loss to a host", "mtr", "mtr-tiny", "mtr -t ", 0),
    T("whatweb", "what a website is built with", "whatweb", "whatweb", "whatweb ", 0),
};
static const tool_t T_WEB[] = {
    T("nikto", "web server vulnerability scan", "nikto", "nikto", "nikto -h ", 0),
    T("sqlmap", "SQL injection testing", "sqlmap", "sqlmap", "sqlmap --wizard", 1),
    T("gobuster", "find hidden paths on a site", "gobuster", "gobuster",
      "gobuster dir -w /usr/share/dirb/wordlists/common.txt -u ", 0),
    T("ffuf", "fast web fuzzer", "ffuf", "ffuf", "ffuf -w /usr/share/dirb/wordlists/common.txt -u http://HOST/FUZZ", 0),
    T("dirb", "web content scanner", "dirb", "dirb", "dirb http://", 0),
    T("wfuzz", "web application fuzzer", "wfuzz", "wfuzz", "wfuzz -h", 1),
    T("curl headers", "what a web server says", "curl", "curl", "curl -sI ", 0),
};
static const tool_t T_PASS[] = {
    T("john", "crack password hashes", "john", "john", "john ", 0),
    T("john benchmark", "speed of this CPU per format", "john", "john", "john --test=5 --format=raw-md5", 1),
    T("hydra", "online login testing", "hydra", "hydra", "hydra -h | head -40", 1),
    T("medusa", "parallel login testing", "medusa", "medusa", "medusa -d", 1),
    T("crunch", "build a word list", "crunch", "crunch", "crunch 4 4 0123456789 -o /root/pins.txt", 0),
    T("hashid", "what kind of hash is this", "hashid", "hashid", "hashid ", 0),
};
static const tool_t T_NET[] = {
    T("tcpdump", "capture packets on wlan0 (Ctrl+C)", "tcpdump", "tcpdump", "tcpdump -i wlan0 -n -c 100", 1),
    T("tshark", "Wireshark in the terminal", "tshark", "tshark", "tshark -i wlan0 -c 100", 1),
    T("netcat", "raw TCP/UDP: connect or listen", "nc", "netcat-traditional", "nc -lvnp 4444", 0),
    T("ncat", "netcat with TLS", "ncat", "ncat", "ncat --ssl ", 0),
    T("socat", "relay anything to anything", "socat", "socat", "socat -h | head -30", 1),
    T("hping3", "craft TCP/IP packets", "hping3", "hping3", "hping3 -S -c 3 -p 80 ", 0),
    T("iperf3", "network speed test", "iperf3", "iperf3", "iperf3 -c ", 0),
    T("macchanger", "show or change the Wi-Fi MAC", "macchanger", "macchanger", "macchanger -s wlan0", 1),
    T("bettercap", "network attacks and monitoring", "bettercap", "bettercap", "bettercap -iface wlan0", 1),
    T("ettercap", "man-in-the-middle suite", "ettercap", "ettercap-text-only", "ettercap -T -i wlan0 ", 0),
};
static const tool_t T_WIFI[] = {
    T("Wi-Fi scan", "nearby networks, channel, signal", "iw", "iw",
      "iw dev wlan0 scan | grep -E 'SSID|signal|DS Parameter'", 1),
    T("wavemon", "live signal monitor (q quits)", "wavemon", "wavemon", "wavemon", 1),
    T("iwconfig", "link, rate, power", "iwconfig", "wireless-tools", "iwconfig wlan0", 1),
    T("aircrack-ng", "crack WPA from a capture file", "aircrack-ng", "aircrack-ng", "aircrack-ng ", 0),
};
static const tool_t T_BT[] = {
    T("hciconfig", "the Bluetooth radio", "hciconfig", "bluez", "hciconfig -a hci0", 1),
    T("Find devices", "classic Bluetooth inquiry", "hcitool", "bluez", "hcitool scan", 1),
    T("Find BLE devices", "Bluetooth Low Energy scan", "hcitool", "bluez", "timeout 15 hcitool lescan", 1),
    T("sdptool", "services a device offers", "sdptool", "bluez", "sdptool browse ", 0),
    T("l2ping", "is a device in range", "l2ping", "bluez", "l2ping -c 3 ", 0),
    T("rfcomm", "serial links to devices", "rfcomm", "bluez", "rfcomm -a", 1),
};
static const tool_t T_PRIV[] = {
    T("tor", "start Tor (SOCKS on 9050)", "tor", "tor", "tor", 1),
    T("proxychains", "run a tool through Tor", "proxychains4", "proxychains4", "proxychains4 curl -s https://check.torproject.org/api/ip", 1),
    T("openvpn", "connect with a .ovpn file", "openvpn", "openvpn", "openvpn --config ", 0),
    T("wireguard", "WireGuard keys and config", "wg", "wireguard-tools", "wg genkey | tee /root/wg.key | wg pubkey", 1),
};
static const tool_t T_RE[] = {
    T("binwalk", "look inside firmware files", "binwalk", "binwalk", "binwalk ", 0),
    T("gdb", "debugger", "gdb", "gdb", "gdb -q ", 0),
    T("strace", "watch a program's system calls", "strace", "strace", "strace -f ", 0),
    T("radare2", "disassembler", "r2", "radare2", "r2 ", 0),
};
static const tool_t T_DEV[] = {
    T("python3", "Python shell", "python3", "python3", "python3", 1),
    T("git", "clone a tool from GitHub", "git", "git", "git clone https://github.com/", 0),
    T("gcc", "compile C on the phone", "gcc", "gcc", "gcc -O2 -o ", 0),
    T("tmux", "split the terminal, keep sessions", "tmux", "tmux", "tmux new -A -s main", 1),
    T("vim", "editor", "vim", "vim", "vim ", 0),
    T("htop", "processes (q quits)", "htop", "htop", "htop", 1),
};
static const tool_t T_EXP[] = {
    T("metasploit", "exploit framework (needs an SD card)", "msfconsole", "metasploit-framework", "msfconsole -q", 1),
    T("searchsploit", "search the exploit database", "searchsploit", "exploitdb", "searchsploit ", 0),
};
#define C(t, p, n, a) {t, p, n, a, (int)(sizeof a / sizeof a[0])}
static const cat_t CATS[] = {
    C("Recon", "net", 0, T_RECON),
    C("Web", "web", 0, T_WEB),
    C("Passwords", "pass", 0, T_PASS),
    C("Network", "net", 0, T_NET),
    C("Wireless", "net", "This chip has no monitor mode: scan and connect, but no capture or injection.", T_WIFI),
    C("Bluetooth", "bt", "The system's Bluetooth keeps running: these tools share the radio with it.", T_BT),
    C("Privacy", "vpn", 0, T_PRIV),
    C("Reverse", "re", 0, T_RE),
    C("Dev", "dev", 0, T_DEV),
    C("Exploit", "full", "About 1.6 GB: move Kali to an ext4 SD card first.", T_EXP),
};
#define NCAT (int)(sizeof CATS / sizeof CATS[0])
#define MAXT 12

static char root[128];
static int installed, have[NCAT][MAXT], ntools, nhave, free_mb, battery;
static int hw_wifi, hw_bt, hw_tun, hw_acc, hw_monitor;
static uint64_t last_scan;
static int sel = -1; /* expanded category */

/* is PATH (inside Kali) an executable? Absolute symlinks (Debian's
 * /etc/alternatives) point inside Kali, not at this system: follow them there. */
static int kali_exec(const char *path) {
  char p[256], l[200];
  snprintf(p, sizeof p, "%s%s", root, path);
  for (int hop = 0; hop < 8; hop++) {
    struct stat st;
    if (lstat(p, &st) != 0) return 0;
    if (!S_ISLNK(st.st_mode)) return S_ISREG(st.st_mode) && (st.st_mode & 0111);
    int n = readlink(p, l, sizeof l - 1);
    if (n <= 0) return 0;
    l[n] = 0;
    if (l[0] == '/') snprintf(p, sizeof p, "%s%s", root, l);
    else { /* relative: replace the last path element */
      char *s = strrchr(p, '/');
      if (!s) return 0;
      s[1] = 0;
      if (strlen(p) + n >= sizeof p) return 0;
      strcat(p, l);
    }
  }
  return 0;
}

static int has_bin(const char *bin) {
  static const char *dirs[] = {"/usr/bin/", "/usr/sbin/", "/usr/local/bin/"}; /* /bin, /sbin link here */
  char p[128];
  for (int i = 0; i < 3; i++) {
    snprintf(p, sizeof p, "%s%s", dirs[i], bin);
    if (kali_exec(p)) return 1;
  }
  return 0;
}

static void scan(void) {
  root[0] = 0;
  installed = 0;
  if (read_str("/data/alm/kali.where", root, sizeof root) == 0 && root[0]) {
    root[strcspn(root, "\n")] = 0;
    if (!strncmp(root, "img:", 4)) snprintf(root, sizeof root, "/data/alm/kali-mnt");
    char p[160];
    snprintf(p, sizeof p, "%s/usr/bin/bash", root);
    installed = access(p, X_OK) == 0;
  }
  ntools = nhave = 0;
  for (int c = 0; c < NCAT; c++)
    for (int i = 0; i < CATS[c].n && i < MAXT; i++) {
      have[c][i] = installed && has_bin(CATS[c].t[i].bin);
      ntools++;
      nhave += have[c][i];
    }
  struct statvfs v;
  free_mb = installed && statvfs(root, &v) == 0 ? (int)((uint64_t)v.f_bavail * v.f_frsize >> 20) : 0;
  battery = read_int("/sys/class/power_supply/battery/capacity", -1);
  hw_wifi = access("/sys/class/net/wlan0", F_OK) == 0;
  hw_bt = access("/sys/class/bluetooth/hci0", F_OK) == 0;
  hw_tun = access("/dev/net/tun", F_OK) == 0;
  hw_acc = access("/sys/class/sensors/accelerometer_sensor", F_OK) == 0;
  hw_monitor = 0; /* bcmdhd on this phone: managed + AP only (see 'kali hw') */
  last_scan = U.t;
}

static void kali_enter(void) { scan(); }

static void dot(int x, int y, uint32_t c) { disc_aa(&U.fb, x, y, 5, c, 255); }

/* one hardware line: status dot, name, what it means for the tools */
static void hw_line(int *y, int ok, const char *name, const char *what) {
  dot(34, *y + 12, ok == 1 ? C_GOOD : ok == 2 ? C_WARN : C_BAD);
  text(&U.fb, F_UI, 19, 50, *y + 1, name, C_TEXT, 255);
  text(&U.fb, F_UI, 16, 182, *y + 3, what, ok ? C_MUTED : C_BAD, 255);
  *y += 32;
}

static void kali_draw(void) {
  if (U.t - last_scan > 1500) scan(); /* tools installed from the terminal show up here */
  else ui_wake(1500 - (int)(U.t - last_scan));
  app_header("Kali Linux");
  rect_t view = app_body();
  clip(&U.fb, view.x, view.y, view.w, view.h);
  static int content_h = 1200;
  int off = ui_scroll(ui_id("kali", 0), view, content_h);
  int W = U.fb.w, y = view.y + 8 - off, y0 = y;
  char b[96];

  /* status card */
  rrect(&U.fb, 14, y, W - 28, 112, 16, C_CARD, 255);
  text(&U.fb, F_UI, 16, 30, y + 14, "KALI LINUX", C_MUTED, 255);
  text(&U.fb, F_UI, 22, 30, y + 36, installed ? "kali-rolling · native root" : "Not installed", C_TEXT, 255);
  if (installed) snprintf(b, sizeof b, tr("%d of %d tools  ·  %d MB free"), nhave, ntools, free_mb);
  else snprintf(b, sizeof b, "Open the shell once to unpack it");
  text(&U.fb, F_MONO, 16, 30, y + 68, b, installed ? C_GOOD : C_MUTED, 255);
  if (installed) {
    /* progress of the catalogue */
    int bw = W - 60;
    rrect(&U.fb, 30, y + 94, bw, 6, 3, C_LINE, 255);
    if (ntools) rrect(&U.fb, 30, y + 94, bw * nhave / ntools, 6, 3, C_ACC, 255);
  }
  if (ui_button(ui_id("k-sh", 0), (rect_t){W - 122, y + 24, 94, 44}, "Shell", B_ACCENT)) term_run("", 1);
  y += 128;

  /* hardware */
  text(&U.fb, F_UI, 15, 22, y, "HARDWARE FOR THE TOOLS", C_MUTED, 255);
  if (ui_button(ui_id("k-hw", 0), (rect_t){W - 132, y - 10, 116, 34}, "Full report", B_GHOST)) term_run("alm-hw", 1);
  y += 30;
  int hy = y;
  ui_card((rect_t){14, y, W - 28, 6 * 32 + 16});
  y += 10;
  hw_line(&y, hw_wifi ? 2 : 0, "Wi-Fi", hw_wifi ? "scan, connect, hotspot · no monitor" : "off: turn on in Network");
  hw_line(&y, hw_bt ? 1 : 0, "Bluetooth", hw_bt ? "hci0 · L2CAP RFCOMM BNEP HIDP" : "off: turn on in Settings");
  hw_line(&y, 1, "Raw sockets", "SYN scans, packet capture, NAT");
  hw_line(&y, hw_tun ? 1 : 0, "Tunnel", hw_tun ? "/dev/net/tun · VPN, Tor" : "missing: open the shell once");
  snprintf(b, sizeof b, tr("%s%s battery %d%%"), hw_acc ? tr("accelerometer · ") : "", tr("vibrator ·"), battery);
  hw_line(&y, 1, "Sensors", b);
  hw_line(&y, 0, "USB host", "none: no external adapters");
  y = hy + 6 * 32 + 16 + 18;

  /* tool catalogue */
  text(&U.fb, F_UI, 15, 22, y, "TOOLS", C_MUTED, 255);
  if (ui_button(ui_id("k-ls", 0), (rect_t){W - 132, y - 10, 116, 34}, "All tools", B_GHOST)) term_run("alm-tools", 1);
  y += 30;
  for (int c = 0; c < NCAT; c++) {
    const cat_t *k = &CATS[c];
    int got = 0;
    for (int i = 0; i < k->n; i++) got += have[c][i];
    rect_t r = {14, y, W - 28, 58};
    if (ui_button(ui_id("k-cat", c), r, "", B_LIST)) sel = sel == c ? -1 : c;
    text(&U.fb, F_UI, 21, 30, y + 8, k->title, C_TEXT, 255);
    snprintf(b, sizeof b, tr("%d of %d installed"), got, k->n);
    text(&U.fb, F_UI, 15, 30, y + 34, b, got == k->n ? C_GOOD : got ? C_MUTED : C_WARN, 255);
    /* open/closed chevron */
    int cx = W - 40, cy = y + 29;
    float a = ui_anim(ui_id("k-chev", c), sel == c ? 1 : 0, 16);
    for (int i = 0; i < 6; i++) {
      if (a > 0.5f) { rect_a(&U.fb, cx - 6 + i, cy - 3 + i, 2, 2, C_MUTED, 255); rect_a(&U.fb, cx + 5 - i, cy - 3 + i, 2, 2, C_MUTED, 255); }
      else { rect_a(&U.fb, cx - 3 + i, cy - 6 + i, 2, 2, C_MUTED, 255); rect_a(&U.fb, cx - 3 + i, cy + 5 - i, 2, 2, C_MUTED, 255); }
    }
    y += 62;
    if (sel != c) continue;

    if (k->note) {
      int h = ui_wrap(30, y, W - 60, k->note, 15, C_WARN, F_UI);
      y += h + 8;
    }
    for (int i = 0; i < k->n; i++) {
      const tool_t *t = &k->t[i];
      rect_t tr = {28, y, W - 42, 54};
      if (ui_button(ui_id("k-t", c * 32 + i), tr, "", B_LIST)) {
        if (!installed) term_run("", 1);
        else if (have[c][i]) term_run(t->cmd, t->run);
        else {
          snprintf(b, sizeof b, "alm-setup %s", t->pkg);
          term_run(b, 1);
        }
      }
      dot(42, y + 17, have[c][i] ? C_GOOD : C_LINE);
      text(&U.fb, F_UI, 19, 56, y + 6, t->name, have[c][i] ? C_TEXT : C_MUTED, 255);
      text(&U.fb, F_UI, 15, 56, y + 31, t->desc, C_MUTED, 255);
      const char *act = have[c][i] ? (t->run ? "Run" : "Type") : "Get";
      int aw = text_width(F_UI, 16, act) + 20;
      rrect(&U.fb, W - 26 - aw, y + 14, aw, 28, 14, have[c][i] ? C_ACC2 : C_CARD2, 255);
      text(&U.fb, F_UI, 16, W - 16 - aw, y + 19, act, have[c][i] ? C_ACC : C_TEXT, 255);
      y += 58;
    }
    if (got < k->n && installed) {
      snprintf(b, sizeof b, tr("Install the %s pack"), k->pack);
      if (ui_button(ui_id("k-pk", c), (rect_t){28, y, W - 42, 46}, b, B_NORMAL)) {
        snprintf(b, sizeof b, "alm-setup %s", k->pack);
        term_run(b, 1);
      }
      y += 54;
    }
    y += 6;
  }

  /* maintenance */
  y += 10;
  text(&U.fb, F_UI, 15, 22, y, "MAINTENANCE", C_MUTED, 255);
  y += 30;
  static const struct { const char *t, *cmd; int run; } M[] = {
      {"Update Kali", "apt-get update && apt-get -y upgrade && apt-get clean", 1},
      {"Tool packs and sizes", "alm-setup packs", 1},
      {"Remove a tool", "alm-setup remove ", 0},
      {"Space used", "df -h / && du -sh /usr /var /root 2>/dev/null", 1},
  };
  for (int i = 0; i < 4; i++) {
    if (ui_button(ui_id("k-m", i), (rect_t){14, y, W - 28, 50}, M[i].t, B_NORMAL) && installed) term_run(M[i].cmd, M[i].run);
    y += 58;
  }
  y += 12;
  content_h = y - y0 + 8;
  clip_reset(&U.fb);
}

const app_t APP_KALI = {"Kali", "tools · hardware", 0, kali_draw, kali_enter, 0, 0, 0};

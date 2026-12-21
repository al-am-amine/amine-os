/* alm-hci: tiny hciconfig replacement for AL-AM-AMINE.
 *   alm-hci            show hci0 state (flags, address, scan mode)
 *   alm-hci up|down    bring the controller up/down
 *   alm-hci scan N     write scan enable (0 off, 2 page, 3 inquiry+page)
 *   alm-hci name STR   set the local name
 *   alm-hci class HEX  set class of device (e.g. 002540 = keyboard) */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define AF_BT 31
#define BTPROTO_HCI 1
#define HCIDEVUP _IOW('H', 201, int)
#define HCIDEVDOWN _IOW('H', 202, int)
#define HCIGETDEVINFO _IOR('H', 211, int)
#define HCISETSCAN _IOW('H', 221, int)
struct hci_dev_req { uint16_t dev_id; uint32_t dev_opt; };
#define SOL_HCI 0
#define HCI_FILTER 2

struct sockaddr_hci { unsigned short family, dev, channel; };
struct hci_dev_stats { uint32_t v[10]; };
struct hci_dev_info {
  uint16_t dev_id;
  char name[8];
  uint8_t bdaddr[6];
  uint32_t flags;
  uint8_t type;
  uint8_t features[8];
  uint32_t pkt_type, link_policy, link_mode;
  uint16_t acl_mtu, acl_pkts, sco_mtu, sco_pkts;
  struct hci_dev_stats stat;
};
struct hci_filter { uint32_t type_mask; uint32_t event_mask[2]; uint16_t opcode; };

static int cmd(int s, uint16_t ogf, uint16_t ocf, const void *p, int n, uint8_t *rsp, int cap) {
  uint16_t op = (ogf << 10) | ocf;
  uint8_t b[260] = {0x01, op & 0xff, op >> 8, (uint8_t)n};
  if (n > 0 && p) memcpy(b + 4, p, n);
  if (write(s, b, 4 + n) != 4 + n) { perror("hci write"); return -1; }
  for (int tries = 0; tries < 20; tries++) {
    struct pollfd pf = {s, POLLIN, 0};
    if (poll(&pf, 1, 1000) <= 0) return -1;
    uint8_t e[260];
    int r = read(s, e, sizeof e);
    if (r < 3 || e[0] != 0x04) continue;
    if (e[1] == 0x0e && r >= 6 && (e[4] | e[5] << 8) == op) { /* command complete */
      int m = r - 6 < cap ? r - 6 : cap;
      if (rsp) memcpy(rsp, e + 6, m);
      return m;
    }
    if (e[1] == 0x0f && r >= 7 && (e[5] | e[6] << 8) == op && e[3]) return -e[3]; /* command status error */
  }
  return -1;
}

int main(int argc, char **argv) {
  int s = socket(AF_BT, SOCK_RAW, BTPROTO_HCI);
  if (s < 0) { perror("hci socket"); return 1; }
  if (argc > 1 && (!strcmp(argv[1], "up") || !strcmp(argv[1], "down"))) {
    int r = ioctl(s, !strcmp(argv[1], "up") ? HCIDEVUP : HCIDEVDOWN, 0);
    if (r < 0 && errno != EALREADY) { perror(argv[1]); return 1; }
    puts("OK");
    return 0;
  }
  if (argc > 2 && !strcmp(argv[1], "scan")) { /* same ioctl hciconfig piscan uses */
    struct hci_dev_req dr = {0, (uint32_t)atoi(argv[2])};
    if (ioctl(s, HCISETSCAN, (unsigned long)&dr) < 0) { perror("setscan"); return 1; }
    puts("OK");
    return 0;
  }
  struct sockaddr_hci a = {AF_BT, 0, 0};
  if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind hci0"); return 1; }
  struct hci_filter f = {1u << 4, {0xffffffff, 0xffffffff}, 0}; /* events only */
  setsockopt(s, SOL_HCI, HCI_FILTER, &f, sizeof f);
  uint8_t r[256] = {0};
  if (argc > 1 && !strcmp(argv[1], "mon")) { /* dump every HCI event (and our view of commands) */
    struct hci_filter fa = {0xffffffff, {0xffffffff, 0xffffffff}, 0};
    setsockopt(s, SOL_HCI, HCI_FILTER, &fa, sizeof fa);
    int secs = argc > 2 ? atoi(argv[2]) : 60;
    uint64_t end = (uint64_t)time(0) + secs;
    setvbuf(stdout, 0, _IOLBF, 0);
    while ((uint64_t)time(0) < end) {
      struct pollfd pf = {s, POLLIN, 0};
      if (poll(&pf, 1, 500) <= 0) continue;
      int n = read(s, r, sizeof r);
      if (n <= 0) break;
      printf("%ld %s", (long)time(0) % 1000, r[0] == 1 ? "CMD" : r[0] == 4 ? "EVT" : r[0] == 2 ? "ACL" : "???");
      for (int i = 1; i < n && i < 40; i++) printf(" %02x", r[i]);
      putchar('\n');
    }
    return 0;
  }
  if (argc > 2 && !strcmp(argv[1], "scan")) {
    uint8_t v = atoi(argv[2]);
    memset(r, 0, sizeof r);
    int n = cmd(s, 0x03, 0x001a, &v, 1, r, sizeof r);
    printf(n >= 1 && r[0] == 0 ? "OK\n" : "ERR %d %d\n", n, r[0]);
    return 0;
  }
  if (argc > 2 && !strcmp(argv[1], "name")) {
    uint8_t nm[248] = {0};
    strncpy((char *)nm, argv[2], 247);
    int n = cmd(s, 0x03, 0x0013, nm, 248, r, sizeof r);
    printf(n >= 1 && r[0] == 0 ? "OK\n" : "ERR\n");
    return 0;
  }
  if (argc > 2 && !strcmp(argv[1], "class")) {
    uint32_t c = strtoul(argv[2], 0, 16);
    uint8_t v[3] = {c & 0xff, c >> 8 & 0xff, c >> 16};
    int n = cmd(s, 0x03, 0x0024, v, 3, r, sizeof r);
    printf(n >= 1 && r[0] == 0 ? "OK\n" : "ERR\n");
    return 0;
  }
  struct hci_dev_info di;
  memset(&di, 0, sizeof di);
  di.dev_id = 0;
  if (ioctl(s, HCIGETDEVINFO, &di) < 0) { perror("devinfo"); return 1; }
  printf("hci0 %02X:%02X:%02X:%02X:%02X:%02X flags=0x%x%s%s%s%s\n", di.bdaddr[5], di.bdaddr[4], di.bdaddr[3], di.bdaddr[2],
         di.bdaddr[1], di.bdaddr[0], di.flags, di.flags & 1 ? " UP" : " DOWN", di.flags & 4 ? " RUNNING" : "",
         di.flags & 8 ? " PSCAN" : "", di.flags & 16 ? " ISCAN" : "");
  if (di.flags & 1) {
    int n = cmd(s, 0x03, 0x0019, 0, 0, r, sizeof r);
    if (n >= 2) printf("scan enable: %d\n", r[1]);
    n = cmd(s, 0x03, 0x0014, 0, 0, r, sizeof r);
    if (n >= 2) printf("name: %.248s\n", r + 1);
    n = cmd(s, 0x03, 0x0023, 0, 0, r, sizeof r);
    if (n >= 4) printf("class: %02x%02x%02x\n", r[3], r[2], r[1]);
  }
  return 0;
}

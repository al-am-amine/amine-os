/* Wi-Fi audio, lossless: the Scream protocol (a Windows virtual sound card
 * that sends the PC's own mix as raw PCM over UDP; also senders for Linux/Mac).
 * 16/24/32-bit at 44.1/48/88.2/96 kHz, bit-exact, no codec in the way: better
 * than any Bluetooth link. Only private-network senders are heard, and when a
 * sender is pinned in Settings, only that one. */
#include "net.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PORT 4010
#define GROUP "239.255.77.77"

static net_sink_fn sink;
static volatile int enabled;
static volatile uint32_t pinned; /* network order; 0 = any private sender */
static char from[24];
static volatile time_t last_rx;
static int fmt_rate, fmt_bits, fmt_ch;

/* the receive loop sleeps until a packet or a change of mind: no timer */
static int wake[2] = {-1, -1};
static pthread_once_t wake_once = PTHREAD_ONCE_INIT;
static void wake_init(void) {
  if (pipe(wake) == 0)
    for (int i = 0; i < 2; i++) fcntl(wake[i], F_SETFL, O_NONBLOCK), fcntl(wake[i], F_SETFD, FD_CLOEXEC);
  else wake[0] = wake[1] = -1;
}
static void wake_drain(void) {
  char b[16];
  while (wake[0] >= 0 && read(wake[0], b, sizeof b) > 0) {}
}

void net_enable(int on) {
  enabled = on;
  pthread_once(&wake_once, wake_init);
  if (wake[1] >= 0) (void)!write(wake[1], "", 1);
}
void net_pin(const char *ip) { struct in_addr a; pinned = ip && *ip && inet_aton(ip, &a) ? a.s_addr : 0; }
int net_streaming(void) { return enabled && time(0) - last_rx < 2; }
const char *net_sender(void) { return from; }
void net_format(char *out, int cap) {
  if (!fmt_rate) snprintf(out, cap, "-");
  else snprintf(out, cap, "PCM %d Hz %d-bit lossless", fmt_rate, fmt_bits);
}

static int private_ip(uint32_t a) { /* host order */
  return (a >> 24) == 10 || (a >> 24) == 127 || (a >> 20) == (172 << 4 | 1) || (a >> 16) == (192 << 8 | 168);
}

void net_run(net_sink_fn fn) {
  sink = fn;
  int s = -1;
  static uint8_t pkt[2048];
  static float pcm[2 * 1152];
  pthread_once(&wake_once, wake_init);
  int tmo = wake[0] >= 0 ? -1 : 1000; /* no pipe: fall back to looking once a second */
  for (;;) {
    if (!enabled) {
      if (s >= 0) { close(s); s = -1; }
      struct pollfd w = {wake[0], POLLIN, 0};
      if (wake[0] >= 0) poll(&w, 1, -1); else sleep(1);
      wake_drain();
      continue;
    }
    if (s < 0) {
      s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
      int one = 1, big = 256 * 1024;
      setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
      setsockopt(s, SOL_SOCKET, SO_RCVBUF, &big, sizeof big);
      struct sockaddr_in a;
      memset(&a, 0, sizeof a);
      a.sin_family = AF_INET;
      a.sin_port = htons(PORT);
      if (bind(s, (struct sockaddr *)&a, sizeof a)) { close(s); s = -1; sleep(2); continue; }
      struct ip_mreq m;
      inet_aton(GROUP, &m.imr_multiaddr);
      m.imr_interface.s_addr = htonl(INADDR_ANY);
      setsockopt(s, IPPROTO_IP, IP_ADD_MEMBERSHIP, &m, sizeof m); /* fails while Wi-Fi is down; unicast still works */
    }
    struct pollfd p[2] = {{s, POLLIN, 0}, {wake[0], POLLIN, 0}};
    if (poll(p, wake[0] >= 0 ? 2 : 1, tmo) <= 0) continue;
    if (p[1].revents) wake_drain();
    if (!(p[0].revents & POLLIN)) continue;
    struct sockaddr_in src;
    socklen_t sl = sizeof src;
    ssize_t n = recvfrom(s, pkt, sizeof pkt, 0, (struct sockaddr *)&src, &sl);
    if (n < 6) continue;
    uint32_t ip = ntohl(src.sin_addr.s_addr);
    if (pinned ? src.sin_addr.s_addr != pinned : !private_ip(ip)) continue;
    /* header: rate code, bits, channels, channel mask (2 bytes) */
    int mult = pkt[0] & 0x7f, base = pkt[0] & 0x80 ? 44100 : 48000, bits = pkt[1], ch = pkt[2];
    if (!mult || ch < 1 || ch > 8 || (bits != 16 && bits != 24 && bits != 32)) continue;
    int rate = base * mult;
    if (rate > 96000 || rate == 88200) continue; /* the DAC takes up to 96 kHz, not 88.2 */
    int bps = bits / 8, frames = (int)(n - 5) / (bps * ch);
    if (frames <= 0) continue;
    if (frames > 1152) frames = 1152;
    const uint8_t *d = pkt + 5;
    for (int i = 0; i < frames; i++)
      for (int c = 0; c < 2; c++) {
        int cc = c < ch ? c : 0;
        const uint8_t *q = d + (i * ch + cc) * bps;
        int32_t v = bps == 2 ? (int32_t)(int16_t)(q[0] | q[1] << 8) << 16
                  : bps == 3 ? (int32_t)((uint32_t)q[0] << 8 | (uint32_t)q[1] << 16 | (uint32_t)q[2] << 24)
                             : (int32_t)((uint32_t)q[0] | (uint32_t)q[1] << 8 | (uint32_t)q[2] << 16 | (uint32_t)q[3] << 24);
        pcm[i * 2 + c] = (float)(v * (1.0 / 2147483648.0));
      }
    snprintf(from, sizeof from, "%s", inet_ntoa(src.sin_addr));
    fmt_rate = rate;
    fmt_bits = bits;
    fmt_ch = ch;
    last_rx = time(0);
    if (sink) sink(pcm, frames, rate);
  }
}

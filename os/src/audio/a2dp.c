/* A2DP sink: phones and computers stream to AL-AM-AMINE as to headphones.
 * Our own AVDTP acceptor (signalling + media on L2CAP PSM 25), our own SDP
 * record, our own SBC decoder. Only paired devices get in: both channels
 * demand an authenticated, encrypted link. */
#include "a2dp.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "sbc.h"

#define AF_BT 31
#define SOL_L2CAP 6
#define L2CAP_OPTIONS 1
#define SOL_BLUETOOTH 274
#define BT_SECURITY 4
#define PSM_AVDTP 25
#define SEID 1

typedef struct { uint8_t b[6]; } __attribute__((packed)) bdaddr_t;
struct sockaddr_l2 { uint16_t family, psm; bdaddr_t bdaddr; uint16_t cid; } __attribute__((packed));
struct l2cap_options { uint16_t omtu, imtu, flush_to; uint8_t mode, fcs, max_tx; uint16_t txwin_size; };
struct bt_security { uint8_t level, key_size; };

static a2dp_sink_fn sink;
static volatile int enabled = 1;
static char peer[24];
static volatile int streaming;
static int cfg_rate, cfg_bitpool, cfg_mode, cfg_sub, cfg_blocks;

/* switching Bluetooth audio off wakes the loop so it drops a phone already playing
 * (it used to refuse only new connections: a connected phone kept sounding) */
static int wake[2] = {-1, -1};
static pthread_once_t wake_once = PTHREAD_ONCE_INIT;
static void wake_init(void) {
  if (pipe(wake) == 0)
    for (int i = 0; i < 2; i++) fcntl(wake[i], F_SETFL, O_NONBLOCK), fcntl(wake[i], F_SETFD, FD_CLOEXEC);
  else wake[0] = wake[1] = -1;
}
void a2dp_enable(int on) {
  enabled = on;
  pthread_once(&wake_once, wake_init);
  if (wake[1] >= 0) (void)!write(wake[1], "", 1);
}
static volatile unsigned lost;
unsigned a2dp_lost(void) { return lost; }
int a2dp_streaming(void) { return streaming; }
const char *a2dp_peer(void) { return peer; }
void a2dp_codec(char *out, int cap) {
  static const char *modes[] = {"mono", "dual", "stereo", "joint"};
  if (!cfg_rate) { snprintf(out, cap, "-"); return; }
  snprintf(out, cap, "SBC %d Hz %s bitpool %d", cfg_rate, modes[cfg_mode & 3], cfg_bitpool);
}

static void logm(const char *f, const char *a) { fprintf(stderr, "a2dp: %s %s\n", f, a ? a : ""); }

/* ------------------------------------------------------------ SDP record */

typedef struct { uint8_t p[256]; int n; } buf_t;
static void u8(buf_t *b, uint8_t v) { if (b->n < (int)sizeof b->p) b->p[b->n++] = v; }
static void de16(buf_t *b, uint16_t v) { u8(b, 0x09); u8(b, v >> 8); u8(b, v); }
static void uuid(buf_t *b, uint16_t v) { u8(b, 0x19); u8(b, v >> 8); u8(b, v); }
static int seq(buf_t *b) { u8(b, 0x36); u8(b, 0); u8(b, 0); return b->n; }
static void end(buf_t *b, int at) { int l = b->n - at; b->p[at - 2] = l >> 8; b->p[at - 1] = l; }
static void str(buf_t *b, const char *s) { int l = strlen(s); u8(b, 0x25); u8(b, l); while (*s) u8(b, *s++); }

static int sdp_fd = -1;
static int sdp_register(void) {
  buf_t r = {{0}, 0};
  int rec = seq(&r), a, c;
  de16(&r, 0x0000); u8(&r, 0x0A); u8(&r, 0x00); u8(&r, 0x01); u8(&r, 0x01); u8(&r, 0x25); /* fixed handle */
  de16(&r, 0x0001); a = seq(&r); uuid(&r, 0x110B); end(&r, a);                            /* AudioSink */
  de16(&r, 0x0004); a = seq(&r);
  c = seq(&r); uuid(&r, 0x0100); de16(&r, PSM_AVDTP); end(&r, c);
  c = seq(&r); uuid(&r, 0x0019); de16(&r, 0x0103); end(&r, c);
  end(&r, a);
  de16(&r, 0x0005); a = seq(&r); uuid(&r, 0x1002); end(&r, a);
  de16(&r, 0x0009); a = seq(&r); c = seq(&r); uuid(&r, 0x110D); de16(&r, 0x0103); end(&r, c); end(&r, a);
  de16(&r, 0x0100); str(&r, "AL-AM-AMINE Audio");
  de16(&r, 0x0311); de16(&r, 0x0003); /* headphone + speaker */
  end(&r, rec);

  if (sdp_fd >= 0) close(sdp_fd);
  sdp_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  struct sockaddr_un ua;
  memset(&ua, 0, sizeof ua);
  ua.sun_family = AF_UNIX;
  strcpy(ua.sun_path, "/dev/socket/bluetooth");
  if (connect(sdp_fd, (struct sockaddr *)&ua, sizeof ua) < 0) { close(sdp_fd); sdp_fd = -1; return -1; }
  uint8_t q[300];
  int plen = 1 + r.n;
  q[0] = 0x75; q[1] = 0; q[2] = 1; q[3] = plen >> 8; q[4] = plen; q[5] = 0;
  memcpy(q + 6, r.p, r.n);
  if (write(sdp_fd, q, 6 + r.n) != 6 + r.n) { close(sdp_fd); sdp_fd = -1; return -1; }
  uint8_t rsp[64];
  ssize_t n = read(sdp_fd, rsp, sizeof rsp);
  if (n >= 9 && rsp[0] == 0x76) { logm("SDP record registered", 0); return 0; }
  close(sdp_fd);
  sdp_fd = -1;
  return -1;
}

/* ------------------------------------------------------------ AVDTP */

static int l2_listen(void) {
  int s = socket(AF_BT, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  if (s < 0) return -1;
  struct l2cap_options o;
  socklen_t ol = sizeof o;
  if (!getsockopt(s, SOL_L2CAP, L2CAP_OPTIONS, &o, &ol)) { o.imtu = 2048; setsockopt(s, SOL_L2CAP, L2CAP_OPTIONS, &o, sizeof o); }
  struct bt_security sec = {2, 0}; /* MEDIUM: authenticated + encrypted, paired devices only */
  setsockopt(s, SOL_BLUETOOTH, BT_SECURITY, &sec, sizeof sec);
  struct sockaddr_l2 a;
  memset(&a, 0, sizeof a);
  a.family = AF_BT;
  a.psm = PSM_AVDTP;
  if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 2)) { close(s); return -1; }
  return s;
}

static int sig = -1, media = -1;
static bdaddr_t sig_addr;
static int remote_seid;
static int opened;
static sbc_t dec;

static void reply(uint8_t label, uint8_t id, const uint8_t *p, int n) {
  uint8_t b[64];
  b[0] = label << 4 | 0x02; /* single packet, response accept */
  b[1] = id;
  if (n < 0 || n > (int)sizeof b - 2) n = 0; /* never overflow b[] from a remote AVDTP payload */
  if (n > 0) memcpy(b + 2, p, n);
  if (write(sig, b, 2 + n) < 0) {}
}
static void reject(uint8_t label, uint8_t id, const uint8_t *p, int n) {
  uint8_t b[16];
  b[0] = label << 4 | 0x03;
  b[1] = id;
  if (n < 0 || n > (int)sizeof b - 2) n = 0; /* never overflow b[] from a remote AVDTP payload */
  if (n > 0) memcpy(b + 2, p, n);
  if (write(sig, b, 2 + n) < 0) {}
}

static const uint8_t CAPS[] = {
    0x01, 0x00,                                     /* media transport */
    0x07, 0x06, 0x00, 0x00, 0xff, 0xff, 2, 53,      /* media codec: audio, SBC, every mode, bitpool 2..53 */
    0x08, 0x00,                                     /* delay reporting */
};

static int cfg_delay;
static void parse_config(const uint8_t *p, int n) {
  cfg_delay = 0;
  for (int i = 0; i + 1 < n;) {
    int cat = p[i], l = p[i + 1];
    if (cat == 0x08) cfg_delay = 1;
    if (cat == 0x07 && l >= 6 && i + 2 + l <= n && p[i + 3] == 0x00) {
      const uint8_t *c = p + i + 4;
      cfg_rate = c[0] & 0x80 ? 16000 : c[0] & 0x40 ? 32000 : c[0] & 0x20 ? 44100 : 48000;
      cfg_mode = c[0] & 0x08 ? 0 : c[0] & 0x04 ? 1 : c[0] & 0x02 ? 2 : 3;
      cfg_blocks = c[1] & 0x80 ? 4 : c[1] & 0x40 ? 8 : c[1] & 0x20 ? 12 : 16;
      cfg_sub = c[1] & 0x08 ? 4 : 8;
      cfg_bitpool = c[3];
    }
    i += 2 + l;
  }
}

static void send_delay(void) { /* our buffering, so the source can keep video in sync */
  static uint8_t label;
  uint16_t d = 2000; /* 200.0 ms in 1/10 ms */
  uint8_t b[5] = {(uint8_t)((label++ & 15) << 4), 0x0D, (uint8_t)(remote_seid << 2), (uint8_t)(d >> 8), (uint8_t)d};
  if (write(sig, b, 5) < 0) {}
}

static void close_media(void) {
  if (media >= 0) close(media);
  media = -1;
  streaming = 0;
}

static void drop_peer(void) {
  close_media();
  if (sig >= 0) close(sig);
  sig = -1;
  opened = 0;
  peer[0] = 0;
  cfg_rate = 0;
  logm("disconnected", 0);
}

static void on_signal(void) {
  uint8_t b[512];
  ssize_t n = read(sig, b, sizeof b);
  if (n <= 0) { drop_peer(); return; }
  if (n < 2) return;
  uint8_t label = b[0] >> 4, ptype = (b[0] >> 2) & 3, mtype = b[0] & 3;
  if (ptype != 0) return;   /* fragmented signalling: our messages are tiny, ignore */
  if (mtype != 0) return;   /* a response to our delay report */
  uint8_t id = b[1] & 0x3f;
  const uint8_t *p = b + 2;
  int pl = n - 2;
  int seid_ok = pl >= 1 && (p[0] >> 2) == SEID;
  switch (id) {
  case 0x01: { /* DISCOVER */
    uint8_t r[2] = {SEID << 2 | (opened ? 2 : 0), 0x00 << 4 | 1 << 3}; /* audio, sink */
    reply(label, id, r, 2);
    break;
  }
  case 0x02:   /* GET_CAPABILITIES: without delay reporting (AVDTP 1.2 peers) */
  case 0x0C: { /* GET_ALL_CAPABILITIES */
    if (!seid_ok) { uint8_t e = 0x12; reject(label, id, &e, 1); break; }
    reply(label, id, CAPS, id == 0x02 ? 10 : sizeof CAPS);
    break;
  }
  case 0x03: /* SET_CONFIGURATION */
    if (!seid_ok || pl < 2) { uint8_t e[2] = {0x00, 0x12}; reject(label, id, e, 2); break; }
    remote_seid = p[1] >> 2;
    parse_config(p + 2, pl - 2);
    reply(label, id, 0, 0);
    if (cfg_delay) send_delay();
    break;
  case 0x04: { /* GET_CONFIGURATION */
    uint8_t r[] = {0x01, 0x00, 0x07, 0x06, 0x00, 0x00, 0, 0, 2, (uint8_t)cfg_bitpool};
    r[6] = (cfg_rate == 16000 ? 0x80 : cfg_rate == 32000 ? 0x40 : cfg_rate == 44100 ? 0x20 : 0x10) | (0x08 >> cfg_mode);
    r[7] = (cfg_blocks == 4 ? 0x80 : cfg_blocks == 8 ? 0x40 : cfg_blocks == 12 ? 0x20 : 0x10) | (cfg_sub == 4 ? 0x08 : 0x04) | 0x01;
    reply(label, id, r, sizeof r);
    break;
  }
  case 0x05: /* RECONFIGURE */
    parse_config(p + 1, pl - 1);
    reply(label, id, 0, 0);
    break;
  case 0x06: opened = 1; reply(label, id, 0, 0); break;           /* OPEN: media channel follows */
  case 0x07: streaming = 1; sbc_reset(&dec); reply(label, id, 0, 0); logm("streaming", peer); break; /* START */
  case 0x09: streaming = 0; reply(label, id, 0, 0); break;        /* SUSPEND */
  case 0x08:                                                      /* CLOSE */
  case 0x0A: reply(label, id, 0, 0); close_media(); opened = 0; break; /* ABORT */
  case 0x0B: reply(label, id, p + 1, pl - 1 > 0 ? pl - 1 : 0); break;  /* SECURITY_CONTROL */
  default: { uint8_t r[2] = {(uint8_t)(label << 4 | 0x01), id}; if (write(sig, r, 2) < 0) {} } /* general reject */
  }
}

static void on_media(void) {
  static uint8_t b[4096];
  static float pcm[2 * 128 * 16];
  ssize_t n = read(media, b, sizeof b);
  if (n <= 0) { close_media(); return; }
  if (n < 13 || (b[0] >> 6) != 2) return;
  { /* RTP sequence: count packets the radio or a busy CPU lost */
    static int have_seq;
    static uint16_t last;
    uint16_t seq = (uint16_t)(b[2] << 8 | b[3]);
    if (have_seq) { uint16_t gap = (uint16_t)(seq - last - 1); if (gap && gap < 1000) lost += gap; }
    last = seq;
    have_seq = 1;
  }
  int off = 12 + (b[0] & 0x0f) * 4;
  if (b[0] & 0x10) { /* RTP header extension */
    if (off + 4 > n) return;
    off += 4 + ((b[off + 2] << 8 | b[off + 3]) * 4);
  }
  if (off >= n) return;
  int nframes = b[off] & 0x0f;
  if (b[off] & 0x80) return; /* fragmented SBC frames: not used by real sources */
  off++;
  int total = 0;
  for (int f = 0; f < nframes && off < n; f++) {
    int got = 0;
    int used = sbc_decode(&dec, b + off, n - off, pcm + total * 2, &got);
    if (used <= 0) break;
    off += used;
    total += got;
    if (total > 128 * 15) break;
  }
  streaming = 1;
  if (total && sink && enabled) sink(pcm, total, dec.rate ? dec.rate : cfg_rate);
}

static void ba2str(const bdaddr_t *b, char *o) { sprintf(o, "%02X:%02X:%02X:%02X:%02X:%02X", b->b[5], b->b[4], b->b[3], b->b[2], b->b[1], b->b[0]); }

void a2dp_run(a2dp_sink_fn fn) {
  sink = fn;
  sbc_reset(&dec);
  pthread_once(&wake_once, wake_init);
  int ls = -1;
  time_t last_sdp = 0;
  for (;;) {
    if (ls < 0) { ls = l2_listen(); if (ls < 0) { sleep(3); continue; } }
    if (sdp_fd < 0 && time(0) - last_sdp > 5) { last_sdp = time(0); sdp_register(); }
    struct pollfd p[4];
    int k = 0, is = -1, im = -1, id = -1;
    p[k++] = (struct pollfd){ls, POLLIN, 0};
    if (sig >= 0) { is = k; p[k++] = (struct pollfd){sig, POLLIN, 0}; }
    if (media >= 0) { im = k; p[k++] = (struct pollfd){media, POLLIN, 0}; }
    if (sdp_fd >= 0) { id = k; p[k++] = (struct pollfd){sdp_fd, POLLIN, 0}; }
    int iw = -1;
    if (wake[0] >= 0) { iw = k; p[k++] = (struct pollfd){wake[0], POLLIN, 0}; }
    if (poll(p, k, sdp_fd < 0 ? 5000 : -1) <= 0) continue; /* a timer only to retry the SDP record */
    if (iw >= 0 && p[iw].revents) { char b[16]; while (read(wake[0], b, sizeof b) > 0) {} }
    if (!enabled && sig >= 0) { drop_peer(); continue; } /* switched off: the phone is let go */
    if (id >= 0 && p[id].revents) { close(sdp_fd); sdp_fd = -1; } /* bluetoothd restarted: register again */
    if (p[0].revents & POLLIN) {
      struct sockaddr_l2 a;
      socklen_t al = sizeof a;
      int c = accept(ls, (struct sockaddr *)&a, &al);
      if (c >= 0) {
        if (!enabled) close(c);
        else if (sig < 0) {
          sig = c;
          sig_addr = a.bdaddr;
          ba2str(&a.bdaddr, peer);
          logm("connected", peer);
        } else if (media < 0 && !memcmp(&a.bdaddr, &sig_addr, 6)) {
          media = c;
          /* room for ~1 s of packets in the kernel: a busy moment never drops audio */
          int rb = 256 * 1024;
          setsockopt(media, SOL_SOCKET, SO_RCVBUF, &rb, sizeof rb);
        }
        else close(c); /* one source at a time */
      }
    }
    if (is >= 0 && (p[is].revents & (POLLIN | POLLHUP | POLLERR))) on_signal();
    if (im >= 0 && media >= 0 && (p[im].revents & (POLLIN | POLLHUP | POLLERR))) on_media();
  }
}

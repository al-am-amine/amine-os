/* ARM64 bionic's static-executable loader rejects a PT_TLS alignment < 64. */
_Thread_local char __attribute__((aligned(64), used)) alm_tls_align_pad;

/* alm-audio: AL-AM-AMINE's sound engine.
 *
 *   Bluetooth (A2DP, SBC) --\
 *                            >-- ring --> DSP (double) --> DAC --> jack / speaker
 *   Wi-Fi (Scream, PCM) ----/
 *
 * Runs as its own process at real-time priority, so the screen never makes it
 * stutter. The DAC follows the source's sample rate (no resampling). When
 * nothing plays for a few seconds the DAC and the amplifier are switched off.
 * Control: text lines on /tmp/alm/audio.sock (the Audio app speaks it). */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <sched.h>
#include <stddef.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "../power.h"
#include "a2dp.h"
#include "dsp.h"
#include "net.h"
#include "out.h"

#define SOCK "/tmp/alm/audio.sock"
#define CONF "/data/alm/audio.conf"
#define RING (1 << 17) /* frames: ~2.7 s at 48 kHz */

/* ------------------------------------------------------------ settings */

static dsp_params_t P = {.volume_db = -12};
static int level = 80;          /* analog stage 0..100 */
static int out_mode;            /* 0 auto (jack, else speaker), 1 jack only, 2 speaker */
static int bt_on = 1, net_on = 0;
static char net_ip[24];
static int buffer_ms = 200;     /* jitter buffer */
static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;
static int dsp_dirty = 1;

static void save(void) {
  FILE *f = fopen(CONF ".tmp", "w");
  if (!f) return;
  fprintf(f, "vol=%.1f\npre=%.1f\nbass=%.1f\ntreble=%.1f\nbal=%.2f\nxfeed=%d\nmono=%d\nlevel=%d\nout=%d\nbt=%d\nnet=%d\nnet_ip=%s\nbuffer=%d\n",
          P.volume_db, P.preamp_db, P.bass_db, P.treble_db, P.balance, P.crossfeed, P.mono, level, out_mode, bt_on, net_on, net_ip, buffer_ms);
  for (int i = 0; i < EQ_BANDS; i++) fprintf(f, "eq%d=%.1f\n", i, P.eq[i]);
  fflush(f);
  fsync(fileno(f));
  fclose(f);
  rename(CONF ".tmp", CONF);
}

static float clampf(float v, float lo, float hi) { return v < lo ? lo : v > hi ? hi : v; }

static int apply(const char *k, const char *v) {
  float f = (float)atof(v);
  int i = atoi(v);
  if (!strcmp(k, "vol")) P.volume_db = clampf(f, -80, 0);
  else if (!strcmp(k, "pre")) P.preamp_db = clampf(f, -12, 12);
  else if (!strcmp(k, "bass")) P.bass_db = clampf(f, -12, 12);
  else if (!strcmp(k, "treble")) P.treble_db = clampf(f, -12, 12);
  else if (!strcmp(k, "bal")) P.balance = clampf(f, -1, 1);
  else if (!strcmp(k, "xfeed")) P.crossfeed = !!i;
  else if (!strcmp(k, "mono")) P.mono = !!i;
  else if (!strcmp(k, "mute")) P.muted = !!i;
  else if (!strcmp(k, "level")) level = i < 0 ? 0 : i > 100 ? 100 : i;
  else if (!strcmp(k, "out")) out_mode = i < 0 || i > 2 ? 0 : i;
  else if (!strcmp(k, "bt")) { bt_on = !!i; a2dp_enable(bt_on); }
  else if (!strcmp(k, "net")) { net_on = !!i; net_enable(net_on); }
  else if (!strcmp(k, "net_ip")) { snprintf(net_ip, sizeof net_ip, "%s", strcmp(v, "-") ? v : ""); net_pin(net_ip); }
  else if (!strcmp(k, "buffer")) buffer_ms = i < 60 ? 60 : i > 1000 ? 1000 : i;
  else if (!strncmp(k, "eq", 2) && k[2] >= '0' && k[2] <= '9' && !k[3]) P.eq[k[2] - '0'] = clampf(f, -12, 12);
  else return -1;
  dsp_dirty = 1;
  return 0;
}

static void load(void) {
  FILE *f = fopen(CONF, "r");
  if (!f) return;
  char line[128];
  while (fgets(line, sizeof line, f)) {
    char *e = strchr(line, '=');
    if (!e) continue;
    *e = 0;
    line[strcspn(line, "\n")] = 0;
    char *v = e + 1;
    v[strcspn(v, "\n")] = 0;
    apply(line, v);
  }
  fclose(f);
}

/* ------------------------------------------------------------ ring */

static float ring[RING * 2];
static unsigned rd, wr;       /* frame counters */
static int ring_rate;
static volatile time_t last_push;
static const char *src_name = "none";
static pthread_cond_t rc = PTHREAD_COND_INITIALIZER;

static void push(const float *pcm, int frames, int rate, const char *name) {
  pthread_mutex_lock(&pm);
  if (rate != ring_rate) { rd = wr; ring_rate = rate; } /* new format: start clean */
  src_name = name;
  if (wr - rd + frames > RING) rd = wr + frames - RING; /* overrun: keep the newest */
  for (int i = 0; i < frames; i++) {
    unsigned j = (wr + i) & (RING - 1);
    ring[j * 2] = pcm[i * 2];
    ring[j * 2 + 1] = pcm[i * 2 + 1];
  }
  wr += frames;
  last_push = time(0);
  pthread_cond_signal(&rc);
  pthread_mutex_unlock(&pm);
}
static void from_bt(const float *p, int n, int r) { if (bt_on && !net_streaming()) push(p, n, r, "bluetooth"); } /* off means silent at once */
static void from_net(const float *p, int n, int r) { push(p, n, r, "wifi"); } /* lossless wins */

/* ------------------------------------------------------------ output */

static volatile float peak[2];
static volatile unsigned xruns, starves;
static volatile int playing, jack, cur_rate;

static void *output(void *a) {
  (void)a;
  struct sched_param sp = {.sched_priority = 20};
  sched_setscheduler(0, SCHED_FIFO, &sp); /* audio must never wait for the screen */
  pcm_t o = {.fd = -1};
  static float buf[PERIOD * 2];
  static int16_t s16[PERIOD * 2];
  int routed = -1, routed_level = -1, idle = 0;
  for (;;) {
    pthread_mutex_lock(&pm);
    int rate = ring_rate;
    unsigned have = wr - rd;
    /* not playing: wait until the jitter buffer has filled */
    if (o.fd < 0) {
      unsigned need = (unsigned)((long long)rate * buffer_ms / 1000);
      if (!have) { /* nothing at all: sleep until a source pushes (no idle wakeups) */
        pthread_cond_wait(&rc, &pm);
        pthread_mutex_unlock(&pm);
        continue;
      }
      if (!rate || have < need) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50 * 1000000;
        if (ts.tv_nsec >= 1000000000) { ts.tv_sec++; ts.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&rc, &pm, &ts);
        pthread_mutex_unlock(&pm);
        continue;
      }
    }
    if (o.fd >= 0 && (unsigned)rate != o.rate) { /* the source changed format */
      pthread_mutex_unlock(&pm);
      pcm_close(&o);
      continue;
    }
    /* Clock drift between the source and our DAC: read one frame more or less
     * per period, resampled with linear interpolation (dropping or repeating a
     * frame clicked).
     * Starving (the source paused or stalled): fade out to silence, wait until
     * half the buffer is back, fade in. A hard cut, or stretching a few frames
     * over a whole period, was the crackle. */
    unsigned target = (unsigned)((long long)rate * buffer_ms / 1000);
    static int starving, fade_in;
    static float tail[2]; /* last samples played: a fade-out starts from them, never a jump to 0 */
    int got = 0;
    if (starving && have >= target / 2 + PERIOD) { starving = 0; fade_in = 1; }
    if (!starving && have < PERIOD + 2) { starving = 1; starves++; }
    if (starving) {
      for (int i = 0; i < PERIOD; i++) {
        float g = i < 256 ? 1 - i / 256.0f : 0;
        buf[i * 2] = tail[0] * g;
        buf[i * 2 + 1] = tail[1] * g;
      }
      tail[0] = tail[1] = 0;
      got = 0;
    } else {
      int take = PERIOD;
      if (have > target * 2 + PERIOD) take = PERIOD + 1;           /* source runs fast */
      else if (have < target / 2 && have >= PERIOD + 2) take = PERIOD - 1; /* source runs slow */
      double step = take == PERIOD ? 1.0 : (double)(take - 1) / (PERIOD - 1);
      for (int i = 0; i < PERIOD; i++) {
        double pos = i * step;
        int k = (int)pos;
        float f = (float)(pos - k);
        unsigned j0 = (rd + k) & (RING - 1), j1 = (rd + k + 1) & (RING - 1);
        buf[i * 2] = ring[j0 * 2] + (ring[j1 * 2] - ring[j0 * 2]) * f;
        buf[i * 2 + 1] = ring[j0 * 2 + 1] + (ring[j1 * 2 + 1] - ring[j0 * 2 + 1]) * f;
      }
      if (fade_in) { /* back from silence: 6 ms ramp */
        for (int i = 0; i < 256; i++) { float g = i / 256.0f; buf[i * 2] *= g; buf[i * 2 + 1] *= g; }
        fade_in = 0;
      }
      got = take;
      tail[0] = buf[(PERIOD - 1) * 2];
      tail[1] = buf[(PERIOD - 1) * 2 + 1];
    }
    rd += got;
    int dirty = dsp_dirty;
    dsp_dirty = 0;
    dsp_params_t p = P;
    int lv = level, om = out_mode;
    pthread_mutex_unlock(&pm);

    idle = got ? 0 : idle + 1;
    if (o.fd >= 0 && idle * PERIOD > rate * 3) { /* 3 s of nothing: DAC and amplifier off */
      pcm_close(&o);
      out_route(0, 0);
      mix_set("Speaker Function", 0);
      routed = -1;
      playing = 0;
      pw_hold("alm-audio", 0); /* silence: the phone may sleep again */
      continue;
    }
    if (o.fd < 0) {
      if (pcm_open(&o, rate)) { sleep(1); continue; }
      pw_hold("alm-audio", 1); /* sound plays with the screen off: never suspend under it */
      dirty = 1;
    }
    int j = jack_plugged(), want = om == 1 ? 1 : om == 2 ? 0 : j;
    /* Jack <-> speaker while a song plays (a setting, or the plug): this period fades
     * out on the old path, then the path switches and the next period fades in. A hard
     * switch at full level popped, and started the speaker amplifier mid-signal. */
    static int route_pending;
    if (routed >= 0 && want != routed && !route_pending) {
      for (int i = 0; i < PERIOD; i++) { float g = 1 - (float)i / PERIOD; buf[i * 2] *= g; buf[i * 2 + 1] *= g; }
      route_pending = 1;
      want = routed; /* the switch waits for the next period */
    } else if (route_pending) {
      route_pending = 0; /* the last period ended at silence: always come back in */
      for (int i = 0; i < 256; i++) { float g = i / 256.0f; buf[i * 2] *= g; buf[i * 2 + 1] *= g; }
    }
    if (want != routed) {
      out_route(want, lv);
      routed = want;
      routed_level = lv;
    } else if (lv != routed_level) {
      out_level(want, lv);
      routed_level = lv;
    }
    if (om == 1 && !j) p.muted = 1; /* "jack only": the speaker stays silent */
    p.speaker = !want;
    static int eff_spk = -1;
    if (p.speaker != eff_spk) { eff_spk = p.speaker; dirty = 1; } /* protection follows the route */
    static int eff_mute = -1;
    if (p.muted != eff_mute) { eff_mute = p.muted; dirty = 1; } /* the jack moved, not a setting */
    if (dirty) dsp_set(&p, rate);
    float pk[2];
    dsp_run(buf, s16, PERIOD, pk);
    if (p.muted) { /* silent output: the meters show what arrives instead */
      pk[0] = pk[1] = 0;
      for (int i = 0; i < PERIOD * 2; i++) { float a = fabsf(buf[i]); if (a > pk[i & 1]) pk[i & 1] = a; }
    }
    peak[0] = pk[0];
    peak[1] = pk[1];
    jack = j;
    cur_rate = rate;
    playing = got > 0 || starving;
    if (pcm_write(&o, s16, PERIOD)) { pcm_close(&o); sleep(1); }
    xruns = o.xruns;
  }
  return 0;
}

/* ------------------------------------------------------------ control */

static void status(char *o, int cap) {
  char codec[64], nf[64];
  a2dp_codec(codec, sizeof codec);
  net_format(nf, sizeof nf);
  pthread_mutex_lock(&pm);
  unsigned have = wr - rd;
  int n = snprintf(o, cap,
                   "playing=%d src=%s rate=%d buf_ms=%u peakL=%.4f peakR=%.4f jack=%d xruns=%u bt=%d bt_peer=%s bt_codec=%s net=%d "
                   "net_from=%s net_fmt=%s vol=%.1f pre=%.1f bass=%.1f treble=%.1f bal=%.2f xfeed=%d mono=%d mute=%d level=%d out=%d "
                   "buffer=%d net_ip=%s lost=%u starves=%u",
                   playing, playing ? src_name : "none", cur_rate, ring_rate ? have * 1000 / ring_rate : 0, peak[0], peak[1], jack, xruns,
                   bt_on, a2dp_peer()[0] ? a2dp_peer() : "-", codec, net_on, net_sender()[0] ? net_sender() : "-", nf, P.volume_db,
                   P.preamp_db, P.bass_db, P.treble_db, P.balance, P.crossfeed, P.mono, P.muted, level, out_mode, buffer_ms,
                   net_ip[0] ? net_ip : "-", a2dp_lost(), starves);
  for (int i = 0; i < EQ_BANDS && n < cap - 16; i++) n += snprintf(o + n, cap - n, " eq%d=%.1f", i, P.eq[i]);
  pthread_mutex_unlock(&pm);
  if (n < cap - 2) { o[n++] = '\n'; o[n] = 0; }
}

static void serve(int c) {
  char line[256];
  ssize_t n = read(c, line, sizeof line - 1);
  if (n <= 0) return;
  line[n] = 0;
  char out[1024] = "OK\n";
  for (char *l = strtok(line, "\n"); l; l = strtok(0, "\n")) {
    char k[32], v[64];
    if (!strcmp(l, "get")) status(out, sizeof out);
    else if (sscanf(l, "set %31s %63s", k, v) == 2) {
      pthread_mutex_lock(&pm);
      int r = apply(k, v);
      pthread_mutex_unlock(&pm);
      snprintf(out, sizeof out, r ? "ERR %s\n" : "OK\n", k);
    } else if (!strcmp(l, "save")) { pthread_mutex_lock(&pm); save(); pthread_mutex_unlock(&pm); }
    else snprintf(out, sizeof out, "ERR\n");
  }
  if (write(c, out, strlen(out)) < 0) {}
}

/* the receivers run real-time too (just below the output): on one core, a busy
 * screen used to delay them until the kernel dropped packets, and the gaps
 * stitched together crackled */
static void rt(int prio) { struct sched_param sp = {.sched_priority = prio}; sched_setscheduler(0, SCHED_FIFO, &sp); }
static void *bt_thread(void *a) { (void)a; rt(18); a2dp_run(from_bt); return 0; }
static void *net_thread(void *a) { (void)a; rt(18); net_run(from_net); return 0; }

int main(void) {
  /* one engine only: a second one used to take over the control socket while
   * the first still held the DAC and the Bluetooth channel. The lock is an
   * abstract socket, so it disappears with the process, even on a crash. */
  int lk = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  struct sockaddr_un la;
  memset(&la, 0, sizeof la);
  la.sun_family = AF_UNIX;
  memcpy(la.sun_path + 1, "alm-audio", 9);
  if (lk < 0 || bind(lk, (struct sockaddr *)&la, (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 10))) {
    fprintf(stderr, "alm-audio: already running\n");
    return 0;
  }
  signal(SIGPIPE, SIG_IGN);
  umask(077);
  mkdir("/tmp/alm", 0700);
  load();
  a2dp_enable(bt_on);
  net_enable(net_on);
  net_pin(net_ip);
  pthread_t t;
  pthread_create(&t, 0, output, 0);
  pthread_create(&t, 0, bt_thread, 0);
  pthread_create(&t, 0, net_thread, 0);

  int ls = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  struct sockaddr_un ua;
  memset(&ua, 0, sizeof ua);
  ua.sun_family = AF_UNIX;
  strcpy(ua.sun_path, SOCK);
  unlink(SOCK);
  if (bind(ls, (struct sockaddr *)&ua, sizeof ua) || listen(ls, 4)) { perror("control socket"); return 1; }
  chmod(SOCK, 0600); /* root only: nothing else on the phone may steer the audio */
  fprintf(stderr, "alm-audio ready\n");
  for (;;) {
    int c = accept4(ls, 0, 0, SOCK_CLOEXEC);
    if (c < 0) continue;
    struct pollfd p = {c, POLLIN, 0};
    if (poll(&p, 1, 1000) > 0) serve(c);
    close(c);
  }
}

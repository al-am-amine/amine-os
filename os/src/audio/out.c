/* Output: the codec's DAC through raw ALSA ioctls (no tinyalsa, no HAL), and
 * the codec mixer (routing to the headphone jack or the speaker, analog gain,
 * the VBC digital gain). */
#include "out.h"

#include <errno.h>
#include <fcntl.h>
#include <sound/asound.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define PCM_DEV "/dev/snd/pcmC0D0p"
#define CTL_DEV "/dev/snd/controlC0"

/* ------------------------------------------------------------ mixer */

static int ctl_fd = -1;

static int ctl_find(const char *name, struct snd_ctl_elem_info *info) {
  if (ctl_fd < 0) ctl_fd = open(CTL_DEV, O_RDWR | O_CLOEXEC);
  if (ctl_fd < 0) return -1;
  static struct snd_ctl_elem_id ids[96];
  static int n = -1;
  if (n < 0) {
    struct snd_ctl_elem_list l;
    memset(&l, 0, sizeof l);
    l.space = 96;
    l.pids = ids;
    if (ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_LIST, &l)) return -1;
    n = l.used;
  }
  for (int i = 0; i < n; i++)
    if (!strcmp((const char *)ids[i].name, name)) {
      memset(info, 0, sizeof *info);
      info->id = ids[i];
      return ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_INFO, info);
    }
  return -1;
}

int mix_set(const char *name, int v) {
  struct snd_ctl_elem_info info;
  if (ctl_find(name, &info)) return -1;
  struct snd_ctl_elem_value val;
  memset(&val, 0, sizeof val);
  val.id = info.id;
  if (info.type == SNDRV_CTL_ELEM_TYPE_INTEGER) {
    if (v < info.value.integer.min) v = info.value.integer.min;
    if (v > info.value.integer.max) v = info.value.integer.max;
  }
  for (unsigned i = 0; i < info.count && i < 8; i++) val.value.integer.value[i] = v; /* bool/int/enum share the slot */
  if (info.type == SNDRV_CTL_ELEM_TYPE_ENUMERATED)
    for (unsigned i = 0; i < info.count && i < 8; i++) val.value.enumerated.item[i] = v;
  return ioctl(ctl_fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &val);
}

int mix_range(const char *name, int *lo, int *hi) {
  struct snd_ctl_elem_info info;
  if (ctl_find(name, &info) || info.type != SNDRV_CTL_ELEM_TYPE_INTEGER) return -1;
  *lo = info.value.integer.min;
  *hi = info.value.integer.max;
  return 0;
}

int jack_plugged(void) {
  int f = open("/sys/class/switch/h2w/state", O_RDONLY);
  if (f < 0) return 0;
  char b[8] = {0};
  if (read(f, b, sizeof b - 1) < 0) b[0] = '0';
  close(f);
  return b[0] != '0';
}

/* the analog stage alone: changing the level never touches the path switches,
 * which on this codec re-trigger the speaker amplifier */
void out_level(int to_jack, int level) {
  int lo = 0, hi = 0;
  const char *l = to_jack ? "HPL Playback Volume" : "SPKL Playback Volume", *r = to_jack ? "HPR Playback Volume" : "SPKR Playback Volume";
  if (!mix_range(l, &lo, &hi)) {
    int v = lo + (hi - lo) * level / 100; /* level: 0..100 of the analog stage */
    mix_set(l, v);
    mix_set(r, v);
  }
}

/* route the DAC to the jack (headphones / line out to speakers) or the speaker */
void out_route(int to_jack, int level) {
  mix_set("Speaker Function", !to_jack);
  mix_set("Speaker2 Function", 0);
  mix_set("Earpiece Function", 0);
  mix_set("HeadPhone Function", to_jack);
  mix_set("HPL Mixer DACLHPL Switch", to_jack);
  mix_set("HPR Mixer DACRHPR Switch", to_jack);
  mix_set("HPL Mixer DACRHPL Switch", 0);
  mix_set("HPR Mixer DACLHPR Switch", 0);
  mix_set("SPKL Mixer DACLSPKL Switch", !to_jack);
  mix_set("SPKL Mixer DACRSPKL Switch", !to_jack); /* one speaker: sum both channels */
  mix_set("SPKR Mixer DACLSPKR Switch", 0);
  mix_set("SPKR Mixer DACRSPKR Switch", 0);
  out_level(to_jack, level);
  /* digital path: VBC unity gain, its own EQ off (ours is exact and ours to tune) */
  mix_set("VBC EQ Switch", 0);
  mix_set("VBC DACL DG Switch", 0);
  mix_set("VBC DACR DG Switch", 0);
}

/* ------------------------------------------------------------ PCM */

static void mask_set(struct snd_pcm_hw_params *p, int param, unsigned v) {
  struct snd_mask *m = &p->masks[param - SNDRV_PCM_HW_PARAM_FIRST_MASK];
  memset(m, 0, sizeof *m);
  m->bits[v >> 5] |= 1u << (v & 31);
}
static void iv_set(struct snd_pcm_hw_params *p, int param, unsigned v) {
  struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
  i->min = i->max = v;
  i->integer = 1;
}
static void iv_min(struct snd_pcm_hw_params *p, int param, unsigned v) {
  struct snd_interval *i = &p->intervals[param - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
  i->min = v;
}

int pcm_open(pcm_t *o, unsigned rate) {
  memset(o, 0, sizeof *o);
  o->fd = open(PCM_DEV, O_RDWR | O_CLOEXEC);
  if (o->fd < 0) { fprintf(stderr, "pcm: open %s: %s\n", PCM_DEV, strerror(errno)); return -1; }
  struct snd_pcm_hw_params p;
  memset(&p, 0, sizeof p);
  for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_MASK - SNDRV_PCM_HW_PARAM_FIRST_MASK; i++) memset(&p.masks[i], 0xff, sizeof p.masks[i]);
  for (int i = 0; i <= SNDRV_PCM_HW_PARAM_LAST_INTERVAL - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL; i++) p.intervals[i].max = ~0u;
  p.rmask = ~0u;
  p.info = ~0u;
  mask_set(&p, SNDRV_PCM_HW_PARAM_ACCESS, SNDRV_PCM_ACCESS_RW_INTERLEAVED);
  mask_set(&p, SNDRV_PCM_HW_PARAM_FORMAT, SNDRV_PCM_FORMAT_S16_LE);
  mask_set(&p, SNDRV_PCM_HW_PARAM_SUBFORMAT, SNDRV_PCM_SUBFORMAT_STD);
  iv_set(&p, SNDRV_PCM_HW_PARAM_CHANNELS, 2);
  iv_set(&p, SNDRV_PCM_HW_PARAM_SAMPLE_BITS, 16);
  iv_set(&p, SNDRV_PCM_HW_PARAM_FRAME_BITS, 32);
  iv_set(&p, SNDRV_PCM_HW_PARAM_RATE, rate);
  iv_set(&p, SNDRV_PCM_HW_PARAM_PERIOD_SIZE, PERIOD);
  iv_min(&p, SNDRV_PCM_HW_PARAM_PERIODS, NPERIODS);
  if (ioctl(o->fd, SNDRV_PCM_IOCTL_HW_REFINE, &p)) {
    struct snd_interval *b = &p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    struct snd_interval *n = &p.intervals[SNDRV_PCM_HW_PARAM_PERIODS - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL];
    fprintf(stderr, "pcm: refine %u Hz: %s (buffer %u..%u periods %u..%u)\n", rate, strerror(errno), b->min, b->max, n->min, n->max);
  }
  if (ioctl(o->fd, SNDRV_PCM_IOCTL_HW_PARAMS, &p)) { fprintf(stderr, "pcm: hw_params %u Hz: %s\n", rate, strerror(errno)); close(o->fd); o->fd = -1; return -1; }
  o->rate = rate;
  o->buffer = p.intervals[SNDRV_PCM_HW_PARAM_BUFFER_SIZE - SNDRV_PCM_HW_PARAM_FIRST_INTERVAL].max;
  struct snd_pcm_sw_params sw;
  memset(&sw, 0, sizeof sw);
  sw.tstamp_mode = SNDRV_PCM_TSTAMP_NONE;
  sw.period_step = 1;
  sw.avail_min = PERIOD;
  sw.start_threshold = PERIOD * 2;
  sw.stop_threshold = o->buffer;
  sw.boundary = o->buffer;
  while (sw.boundary * 2 <= 0x7fffffffu - o->buffer) sw.boundary *= 2;
  ioctl(o->fd, SNDRV_PCM_IOCTL_SW_PARAMS, &sw);
  ioctl(o->fd, SNDRV_PCM_IOCTL_PREPARE);
  return 0;
}

int pcm_write(pcm_t *o, const int16_t *s, unsigned frames) {
  struct snd_xferi x;
  while (frames) {
    x.result = 0;
    x.buf = (void *)s;
    x.frames = frames;
    if (ioctl(o->fd, SNDRV_PCM_IOCTL_WRITEI_FRAMES, &x)) {
      if (errno == EPIPE || errno == ESTRPIPE) { o->xruns++; ioctl(o->fd, SNDRV_PCM_IOCTL_PREPARE); continue; }
      if (errno == EINTR) continue;
      fprintf(stderr, "pcm: write: %s\n", strerror(errno));
      return -1;
    }
    s += x.result * 2;
    frames -= x.result;
  }
  return 0;
}

void pcm_close(pcm_t *o) {
  if (o->fd >= 0) {
    ioctl(o->fd, SNDRV_PCM_IOCTL_DRAIN);
    close(o->fd);
  }
  o->fd = -1;
}

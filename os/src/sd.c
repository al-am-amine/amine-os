/* AL-AM-AMINE SD card.
 *
 * The card is never used in the clear. Layout of the whole card:
 *   sector 0..7   header: magic, Argon2 salt, the card's 256-bit volume key
 *                 sealed with XChaCha20-Poly1305
 *   sector 8..15  a copy of the header, written (and flushed) first, so a
 *                 power cut while the key is re-sealed never loses the card
 *   sector 2048.. dm-crypt (aes-cbc-essiv:sha256) holding one ext4 volume
 * The sealing key is BLAKE2b(device secret on /data, Argon2(owner secret)):
 * the card alone is useless even to someone who knows the code, and the phone
 * alone needs the code. The card opens at the owner's first unlock (off the
 * screen thread) and stays mounted at /sdcard until it is pulled.
 *
 * Once open the system leans on it: home for files and music, an encrypted
 * swap file (below zram in priority), and rolling copies of the vault, the
 * lock and the settings. */
#include "sd.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <linux/netlink.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../third_party/monocypher/monocypher.h"
#include "rand.h"

#define MNT "/sdcard"
#define DEVKEY "/data/alm/sd.key"
#define DMNAME "almsd"
#define HDR_SIZE 4096
#define DATA_OFF 2048 /* sectors: 1 MiB, erase-block aligned */
#define KDF_BLOCKS 8192
#define KDF_PASSES 2
#define SWAP_MB 256
#define KEEP_BACKUPS 10
static const char MAGIC[8] = {'A', 'L', 'M', 'S', 'D', '0', '0', '1'};

typedef struct {
  char magic[8];
  uint32_t blocks, passes;
  uint8_t salt[16], nonce[24], mac[16], sealed[32];
} hdr_t;

static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int state = SD_NONE, armed;
static int reset_req;          /* factory reset asks the watch thread to tear a card down */
static char msg[96] = "No card";
static char secret[96];        /* handed over by the lock, wiped once used */
static int secret_new;         /* 1: it is a new code (re-seal), 0: an unlock */
static int have_secret;
static uint8_t master[32];     /* the open card's volume key (the kernel has it too) */
static int master_ok;
static char rawdev[64];        /* the card's block device */
static unsigned long long sectors;
static dev_t rawrdev;
static long long free_mb, total_mb;

static void set(int st, const char *s) {
  pthread_mutex_lock(&m);
  state = st;
  snprintf(msg, sizeof msg, "%s", s);
  pthread_mutex_unlock(&m);
}

int sd_state(void) { return state; }
const char *sd_message(void) { return msg; }
void sd_free(long long *f, long long *t) { *f = free_mb; *t = total_mb; }
int sd_prepare_armed(void) { return armed; }
void sd_prepare_arm(int on) { armed = on; }

static void hand_over(const char *s, int is_new) {
  pthread_mutex_lock(&m);
  snprintf(secret, sizeof secret, "%s", s);
  secret_new = is_new;
  have_secret = 1;
  pthread_cond_broadcast(&cv);
  pthread_mutex_unlock(&m);
}
void sd_on_unlock(const char *s) { hand_over(s, 0); }
void sd_on_new_code(const char *s) { hand_over(s, 1); }

/* ------------------------------------------------------------ helpers */


static int run(const char *const argv[]) {
  pid_t p = fork();
  if (p == 0) {
    int n = open("/dev/null", O_RDWR);
    if (n >= 0) { dup2(n, 0); dup2(n, 1); dup2(n, 2); }
    execv(argv[0], (char *const *)argv);
    _exit(127);
  }
  if (p < 0) return -1;
  int st;
  while (waitpid(p, &st, 0) < 0 && errno == EINTR) {}
  return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static const char *tool(const char *name) { /* our copy first: stock /system is going away */
  static char p[64];
  snprintf(p, sizeof p, "/data/alm/bin/%s", name);
  if (access(p, X_OK) == 0) return p;
  snprintf(p, sizeof p, "/system/bin/%s", name);
  return p;
}

static int device_key(uint8_t k[32], int create) {
  int f = open(DEVKEY, O_RDONLY);
  if (f >= 0) {
    int ok = read(f, k, 32) == 32;
    close(f);
    return ok ? 0 : -1;
  }
  if (!create) return -1;
  if (alm_random(k, 32)) return -1;
  f = open(DEVKEY ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (f < 0) return -1;
  int ok = write(f, k, 32) == 32 && fsync(f) == 0;
  close(f);
  return ok && rename(DEVKEY ".tmp", DEVKEY) == 0 ? 0 : -1;
}

/* sealing key = BLAKE2b(device key, Argon2i(owner secret, salt)) */
static int seal_key(uint8_t out[32], const char *sec, const uint8_t salt[16], uint32_t blocks, uint32_t passes, int create) {
  uint8_t dk[32], a[32];
  if (device_key(dk, create)) return -1;
  void *work = malloc((size_t)blocks * 1024);
  if (!work) return -1;
  crypto_argon2_config cfg = {CRYPTO_ARGON2_I, blocks, passes, 1};
  crypto_argon2_inputs in = {(const uint8_t *)sec, salt, (uint32_t)strlen(sec), 16};
  crypto_argon2(a, 32, work, cfg, in, crypto_argon2_no_extras);
  crypto_wipe(work, (size_t)blocks * 1024);
  free(work);
  crypto_blake2b_keyed(out, 32, dk, 32, a, 32);
  crypto_wipe(dk, 32);
  crypto_wipe(a, 32);
  return 0;
}

/* ------------------------------------------------------------ the card */

static int find_card(void) {
  const char *o = getenv("ALM_SD_DEV"); /* tests: a loop device stands in for the card */
  char sys[96], buf[32];
  struct stat st;
  if (o && *o) {
    if (stat(o, &st) || !S_ISBLK(st.st_mode)) return 0;
    snprintf(rawdev, sizeof rawdev, "%s", o);
    rawrdev = st.st_rdev;
    const char *b = strrchr(o, '/');
    snprintf(sys, sizeof sys, "/sys/block/%s/size", b ? b + 1 : o);
  } else {
    FILE *f = fopen("/sys/block/mmcblk1/dev", "r");
    unsigned ma, mi;
    if (!f) return 0;
    int ok = fscanf(f, "%u:%u", &ma, &mi) == 2;
    fclose(f);
    if (!ok) return 0;
    rawrdev = makedev(ma, mi);
    snprintf(rawdev, sizeof rawdev, "/dev/block/almsd-raw");
    if (stat(rawdev, &st) || st.st_rdev != rawrdev) {
      unlink(rawdev);
      if (mknod(rawdev, S_IFBLK | 0600, rawrdev)) return 0;
    }
    snprintf(sys, sizeof sys, "/sys/block/mmcblk1/size");
  }
  FILE *f = fopen(sys, "r");
  if (!f) return 0;
  sectors = 0;
  if (fgets(buf, sizeof buf, f)) sectors = strtoull(buf, 0, 10);
  fclose(f);
  return sectors > DATA_OFF + 65536; /* at least ~33 MB */
}

/* copy 0 = the header at the start, 1 = its copy right after it */
static int read_hdr_at(hdr_t *h, int copy) {
  int f = open(rawdev, O_RDONLY);
  if (f < 0) return -1;
  int ok = pread(f, h, sizeof *h, (off_t)copy * HDR_SIZE) == (ssize_t)sizeof *h;
  close(f);
  return ok && !memcmp(h->magic, MAGIC, 8) && h->blocks >= 8 && h->blocks <= 65536 && h->passes >= 1 && h->passes <= 8 ? 0 : -1;
}

static int read_hdr(hdr_t *h) { return read_hdr_at(h, 0) && read_hdr_at(h, 1) ? -1 : 0; }

static int write_hdr(const hdr_t *h) {
  uint8_t blk[HDR_SIZE];
  if (alm_random(blk, sizeof blk)) return -1; /* the unused part looks like the rest of the card */
  memcpy(blk, h, sizeof *h);
  int f = open(rawdev, O_WRONLY);
  if (f < 0) return -1;
  /* the copy first: whichever write a power cut interrupts, the other holds a whole header */
  int ok = pwrite(f, blk, sizeof blk, HDR_SIZE) == (ssize_t)sizeof blk && fsync(f) == 0 &&
           pwrite(f, blk, sizeof blk, 0) == (ssize_t)sizeof blk && fsync(f) == 0;
  close(f);
  crypto_wipe(blk, sizeof blk);
  return ok ? 0 : -1;
}

/* ------------------------------------------------------------ dm-crypt */

static void dm_hdr(struct dm_ioctl *io, size_t size) {
  memset(io, 0, size);
  io->version[0] = DM_VERSION_MAJOR;
  io->data_size = size;
  io->data_start = sizeof *io;
  snprintf(io->name, sizeof io->name, "%s", DMNAME);
}

static void dm_remove(void) {
  int fd = open("/dev/device-mapper", O_RDWR);
  if (fd < 0) return;
  struct dm_ioctl io;
  dm_hdr(&io, sizeof io);
  ioctl(fd, DM_DEV_REMOVE, &io);
  close(fd);
}

/* maps the encrypted area; returns the clear device's path in out */
static int dm_open(const uint8_t key[32], char *out, int cap) {
  int fd = open("/dev/device-mapper", O_RDWR);
  if (fd < 0) return -1;
  static char buf[1024];
  struct dm_ioctl *io = (struct dm_ioctl *)buf;
  dm_remove(); /* a stale mapping from a pulled card */
  dm_hdr(io, sizeof buf);
  if (ioctl(fd, DM_DEV_CREATE, io)) { close(fd); return -1; }
  dev_t dev = io->dev;

  dm_hdr(io, sizeof buf);
  io->target_count = 1;
  struct dm_target_spec *t = (struct dm_target_spec *)(buf + sizeof *io);
  t->sector_start = 0;
  t->length = sectors - DATA_OFF;
  snprintf(t->target_type, sizeof t->target_type, "crypt");
  char *p = (char *)(t + 1), hexk[65];
  for (int i = 0; i < 32; i++) snprintf(hexk + i * 2, 3, "%02x", key[i]);
  int n = snprintf(p, buf + sizeof buf - p, "aes-cbc-essiv:sha256 %s 0 %u:%u %d", hexk, major(rawrdev), minor(rawrdev), DATA_OFF);
  crypto_wipe(hexk, sizeof hexk);
  t->next = 0;
  io->data_size = sizeof *io + sizeof *t + n + 1;
  io->data_size = (io->data_size + 7) & ~7u;
  int bad = ioctl(fd, DM_TABLE_LOAD, io);
  crypto_wipe(p, n);
  if (!bad) {
    dm_hdr(io, sizeof buf);
    bad = ioctl(fd, DM_DEV_SUSPEND, io); /* no suspend flag: resume, i.e. go live */
  }
  close(fd);
  if (bad) { dm_remove(); return -1; }
  snprintf(out, cap, "/dev/block/dm-%u", minor(dev));
  unlink(out);
  if (mknod(out, S_IFBLK | 0600, dev)) { dm_remove(); return -1; }
  return 0;
}

/* ------------------------------------------------------------ use it */

static void stat_free(void) {
  struct statfs s;
  if (statfs(MNT, &s)) return;
  free_mb = (long long)s.f_bavail * s.f_bsize >> 20;
  total_mb = (long long)s.f_blocks * s.f_bsize >> 20;
}

static void layout(void) {
  mkdir(MNT "/home", 0700);
  mkdir(MNT "/music", 0700);
  mkdir(MNT "/.alm", 0700);
  mkdir(MNT "/.alm/backup", 0700);
}

/* swap on the card, used only once zram (priority 100) is full */
static void swap_on(void) {
#define SW MNT "/.alm/swap"
  const char *sw = SW;
  long long want = (long long)SWAP_MB << 20;
  if (total_mb < 2048) return; /* small cards keep their space */
  struct stat st;
  if (stat(sw, &st) || st.st_size != want) {
    int f = open(SW ".tmp", O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (f < 0) return;
    static char z[1 << 16];
    memset(z, 0, sizeof z);
    long long done = 0;
    while (done < want && write(f, z, sizeof z) == (ssize_t)sizeof z) done += sizeof z;
    fsync(f);
    close(f);
    if (done < want) { unlink(SW ".tmp"); return; }
    const char *mk[] = {"/data/alm/bin/busybox", "mkswap", SW ".tmp", 0};
    if (run(mk)) { unlink(SW ".tmp"); return; }
    rename(SW ".tmp", sw); /* bionic rename() needs renameat2, missing on 3.0 */
  }
  syscall(__NR_swapon, sw, 0x8000 /* SWAP_FLAG_PREFER */ | 10);
}

static int copy_file(const char *from, const char *to) {
  int a = open(from, O_RDONLY);
  if (a < 0) return -1;
  int b = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (b < 0) { close(a); return -1; }
  char buf[8192];
  ssize_t n;
  int ok = 1;
  while ((n = read(a, buf, sizeof buf)) > 0)
    if (write(b, buf, n) != n) { ok = 0; break; }
  if (fsync(b)) ok = 0;
  close(a);
  close(b);
  return ok && n == 0 ? 0 : -1;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* a copy of the owner's data whenever any of it changed; the newest few stay */
static void backup(void) {
  static const char *files[] = {"/data/alm/vault.alm", "/data/alm/lock.conf", "/data/alm/settings.conf"};
  static time_t seen;
  time_t newest = 0;
  struct stat st;
  for (int i = 0; i < 3; i++)
    if (!stat(files[i], &st) && st.st_mtime > newest) newest = st.st_mtime;
  if (!newest || newest == seen) return;
  char dir[96], t[32], to[160];
  time_t now = time(0);
  strftime(t, sizeof t, "%Y%m%d-%H%M%S", localtime(&now));
  snprintf(dir, sizeof dir, MNT "/.alm/backup/%s", t);
  if (mkdir(dir, 0700) && errno != EEXIST) return;
  for (int i = 0; i < 3; i++) {
    if (access(files[i], R_OK)) continue;
    snprintf(to, sizeof to, "%s/%s", dir, strrchr(files[i], '/') + 1);
    if (copy_file(files[i], to)) return;
  }
  sync();
  seen = newest;
  /* prune */
  DIR *d = opendir(MNT "/.alm/backup");
  if (!d) return;
  char *names[256];
  int n = 0;
  struct dirent *e;
  while ((e = readdir(d)) && n < 256)
    if (e->d_name[0] != '.') names[n++] = strdup(e->d_name);
  closedir(d);
  qsort(names, n, sizeof *names, cmp_str);
  for (int i = 0; i < n; i++) {
    if (i < n - KEEP_BACKUPS) {
      for (int k = 0; k < 3; k++) {
        snprintf(to, sizeof to, MNT "/.alm/backup/%s/%s", names[i], strrchr(files[k], '/') + 1);
        unlink(to);
      }
      snprintf(to, sizeof to, MNT "/.alm/backup/%s", names[i]);
      rmdir(to);
    }
    free(names[i]);
  }
}

static int mount_it(const char *dev, int fresh) {
  mkdir(MNT, 0700);
  if (!fresh) {
    const char *fs[] = {tool("e2fsck"), "-p", dev, 0};
    int r = run(fs);
    if (r < 0 || r > 2) set(SD_BUSY, "Card needed repairs");
  }
  if (mount(dev, MNT, "ext4", MS_NOATIME | MS_NODEV | MS_NOSUID, "barrier=1")) return -1;
  chmod(MNT, 0700);
  layout();
  stat_free();
  return 0;
}

static int open_card(const uint8_t key[32]) {
  char dev[48];
  if (dm_open(key, dev, sizeof dev)) { set(SD_ERROR, "Card encryption failed"); return -1; }
  if (mount_it(dev, 0)) { dm_remove(); set(SD_ERROR, "Card could not be mounted"); return -1; }
  return 0;
}

static void unlock_card(const char *sec) {
  hdr_t h;
  uint8_t sk[32], key[32];
  int bad = 1, seen = 0;
  for (int copy = 0; copy < 2 && bad; copy++) { /* the header, then its copy */
    if (read_hdr_at(&h, copy)) continue;
    if (!seen++) set(SD_BUSY, "Opening card...");
    if (seal_key(sk, sec, h.salt, h.blocks, h.passes, 0)) break;
    bad = crypto_aead_unlock(key, h.mac, sk, h.nonce, (const uint8_t *)MAGIC, 8, h.sealed, 32);
    crypto_wipe(sk, 32);
  }
  if (!seen) return;
  if (bad) { set(SD_LOCKED, "Card belongs to another device"); return; }
  if (open_card(key)) { crypto_wipe(key, 32); return; }
  memcpy(master, key, 32);
  master_ok = 1;
  crypto_wipe(key, 32);
  set(SD_READY, "Encrypted - ready");
  swap_on();
  backup();
}

static int seal(const char *sec, int create) {
  hdr_t h;
  uint8_t sk[32];
  memset(&h, 0, sizeof h);
  memcpy(h.magic, MAGIC, 8);
  h.blocks = KDF_BLOCKS;
  h.passes = KDF_PASSES;
  if (alm_random(h.salt, 16) || alm_random(h.nonce, 24)) return -1;
  if (seal_key(sk, sec, h.salt, h.blocks, h.passes, create)) return -1;
  crypto_aead_lock(h.sealed, h.mac, sk, h.nonce, (const uint8_t *)MAGIC, 8, master, 32);
  crypto_wipe(sk, 32);
  int r = write_hdr(&h);
  crypto_wipe(&h, sizeof h);
  return r;
}

static void prepare_card(const char *sec) {
  armed = 0;
  set(SD_BUSY, "Encrypting card...");
  if (alm_random(master, 32)) { set(SD_ERROR, "No randomness for the card key"); return; }
  master_ok = 1;
  /* checked: an old header still on the card must not pass for the new one */
  if (seal(sec, 1)) { master_ok = 0; crypto_wipe(master, 32); set(SD_ERROR, "Card is read-only or faulty"); return; }
  char dev[48];
  if (dm_open(master, dev, sizeof dev)) { set(SD_ERROR, "Card encryption failed"); return; }
  set(SD_BUSY, "Formatting card...");
  const char *mk[] = {tool("make_ext4fs"), "-L", "alm", dev, 0};
  if (run(mk)) { dm_remove(); set(SD_ERROR, "Formatting failed"); return; }
  if (mount_it(dev, 1)) { dm_remove(); set(SD_ERROR, "Card could not be mounted"); return; }
  set(SD_READY, "Encrypted - ready");
  swap_on();
  backup();
}

static void card_gone(void) {
  syscall(__NR_swapoff, MNT "/.alm/swap");
  umount2(MNT, MNT_DETACH);
  dm_remove();
  crypto_wipe(master, 32);
  master_ok = 0;
  free_mb = total_mb = 0;
}

/* Card insertion and removal arrive as kernel uevents, so the watcher sleeps
 * until one names the card instead of looking every 2 s. */
static int card_event;
static void *uevents(void *a) {
  int s = (int)(intptr_t)a;
  static char b[2048];
  for (;;) {
    ssize_t n = recv(s, b, sizeof b - 1, 0);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    b[n] = 0; /* "add@/devices/.../block/mmcblk1" first */
    if (!strstr(b, "/block/mmcblk1")) continue;
    pthread_mutex_lock(&m);
    card_event = 1;
    pthread_cond_broadcast(&cv);
    pthread_mutex_unlock(&m);
  }
  close(s);
  return 0;
}

static int uevents_start(void) {
  const char *o = getenv("ALM_SD_DEV");
  if (o && *o) return 0; /* a test loop device: keep looking every 2 s */
  int s = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
  if (s < 0) return 0;
  struct sockaddr_nl a;
  memset(&a, 0, sizeof a);
  a.nl_family = AF_NETLINK;
  a.nl_groups = 1;
  pthread_t t;
  if (bind(s, (struct sockaddr *)&a, sizeof a) || pthread_create(&t, 0, uevents, (void *)(intptr_t)s)) {
    close(s);
    return 0;
  }
  pthread_detach(t);
  return 1;
}

static void *watch(void *a) {
  (void)a;
  int evented = uevents_start();
  mlock(master, sizeof master);
  mlock(secret, sizeof secret);
  int present = 0;
  time_t last_backup = 0;
  for (;;) {
    pthread_mutex_lock(&m);
    int rr = reset_req; reset_req = 0;
    pthread_mutex_unlock(&m);
    if (rr) { card_gone(); armed = 0; set(SD_NONE, "No card"); present = 0; } /* factory reset */
    int now_present = find_card();
    if (!now_present && present) { card_gone(); set(SD_NONE, "No card"); }
    if (now_present && !present) {
      hdr_t h;
      if (read_hdr(&h)) set(SD_BLANK, "Card not prepared");
      else set(SD_LOCKED, "Opens at the next unlock");
    }
    present = now_present;

    pthread_mutex_lock(&m);
    char sec[96];
    int got = have_secret, is_new = secret_new;
    if (got) { memcpy(sec, secret, sizeof sec); crypto_wipe(secret, sizeof secret); have_secret = 0; }
    pthread_mutex_unlock(&m);
    if (got) {
      if (present && is_new && master_ok && seal(sec, 0)) set(SD_ERROR, "Card key not moved to the new code");
      else if (present && armed && state != SD_READY) prepare_card(sec); /* the owner chose to erase it */
      else if (present && state == SD_LOCKED) unlock_card(sec);
      crypto_wipe(sec, sizeof sec);
    }
    if (state == SD_READY && time(0) - last_backup >= 60) {
      backup();
      stat_free();
      last_backup = time(0);
    }

    /* wake for: the unlock secret, a card uevent, the next backup; without uevents, every 2 s */
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += !evented ? 2 : state == SD_READY ? 60 : 0;
    pthread_mutex_lock(&m);
    if (!have_secret && !card_event) {
      if (evented && state != SD_READY) pthread_cond_wait(&cv, &m);
      else pthread_cond_timedwait(&cv, &m, &ts);
    }
    card_event = 0;
    pthread_mutex_unlock(&m);
  }
  return 0;
}

void sd_reset_key(void) { /* factory reset: forget this phone's card key, tear a card down */
  int f = open(DEVKEY, O_WRONLY | O_NOFOLLOW);
  if (f >= 0) { uint8_t z[32]; if (!alm_random(z, 32)) { write(f, z, 32); } fsync(f); close(f); crypto_wipe(z, sizeof z); }
  unlink(DEVKEY); /* overwrite first: unlink alone leaves the key on flash */
  pthread_mutex_lock(&m);
  reset_req = 1;            /* teardown runs on the watch thread (owns master/state) */
  pthread_cond_signal(&cv);
  pthread_mutex_unlock(&m);
}

void sd_init(void) {
  pthread_t t;
  pthread_attr_t at;
  pthread_attr_init(&at);
  pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
  pthread_create(&t, &at, watch, 0);
}

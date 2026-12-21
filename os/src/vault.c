#include "vault.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include "../third_party/monocypher/monocypher.h"
#include "rand.h"

vault_t V;
const char *vault_kind_name[V_NKIND] = {"login", "email", "key", "note", "card"};

static const char MAGIC[6] = {'A', 'L', 'M', 'V', '1', '\n'};
#define HDR (6 + 4 + 4 + 16 + 24 + 16 + 4) /* 74 */
#define OFF_NONCE 30
#define OFF_MAC 54
#define OFF_LEN 70
#define KDF_BLOCKS 16384 /* 16 MiB of RAM per guess */
#define KDF_PASSES 3


/* NDK r28 bionic implements rename() with renameat2, which kernel 3.0 lacks */
static int krename(const char *a, const char *b) { return rename(a, b); }

static void put32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static uint32_t get32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

void vault_init(const char *path) {
  snprintf(V.path, sizeof V.path, "%s", path);
  if (!V.e) {
    V.e = mmap(0, sizeof(ventry_t) * V_MAX, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    mlock(V.e, sizeof(ventry_t) * V_MAX); /* secrets never reach zram/swap */
  }
}

int vault_exists(void) {
  struct stat st;
  return stat(V.path, &st) == 0 && st.st_size >= HDR;
}

static int derive(const char *master) {
  void *work = malloc((size_t)V.blocks * 1024);
  if (!work) { perror("kdf alloc"); return -2; }
  crypto_argon2_config cfg = {CRYPTO_ARGON2_I, V.blocks, V.passes, 1};
  crypto_argon2_inputs in = {(const uint8_t *)master, V.salt, (uint32_t)strlen(master), 16};
  crypto_argon2(V.key, 32, work, cfg, in, crypto_argon2_no_extras);
  crypto_wipe(work, (size_t)V.blocks * 1024);
  free(work);
  return 0;
}

static void make_ad(uint8_t ad[HDR - 16], const uint8_t *hdr) {
  memcpy(ad, hdr, OFF_MAC);
  memcpy(ad + OFF_MAC, hdr + OFF_LEN, 4);
}

/* ---------------------------------------------------------- serialization */

static void clean(char *s) {
  for (; *s; s++) if (*s == 0x1e || *s == 0x1f) *s = ' ';
}

static size_t serialize(uint8_t **out) {
  size_t cap = 64, n = 0;
  for (int i = 0; i < V.n; i++) cap += sizeof(ventry_t) + 64;
  char *b = malloc(cap);
  if (!b) { *out = 0; return 0; }
  b[0] = 0;
  for (int i = 0; i < V.n; i++) {
    ventry_t *e = &V.e[i];
    clean(e->title); clean(e->user); clean(e->pass); clean(e->url); clean(e->notes);
    if (n >= cap) break;
    n += snprintf(b + n, cap - n, "%s\x1f%s\x1f%s\x1f%s\x1f%s\x1f%s\x1f%u\x1f%lld\x1e", vault_kind_name[e->kind], e->title,
                  e->user, e->pass, e->url, e->notes, e->uses, (long long)e->updated);
  }
  *out = (uint8_t *)b;
  return n;
}

static void field(char **p, char *dst, size_t cap) {
  char *s = *p, *end = strchr(s, 0x1f);
  size_t l = end ? (size_t)(end - s) : strlen(s);
  if (l >= cap) l = cap - 1;
  memcpy(dst, s, l);
  dst[l] = 0;
  *p = end ? end + 1 : s + strlen(s);
}

static void parse(char *plain) {
  V.n = 0;
  char *rec = plain;
  while (*rec && V.n < V_MAX) {
    char *next = strchr(rec, 0x1e);
    if (next) *next = 0;
    ventry_t *e = &V.e[V.n];
    memset(e, 0, sizeof *e);
    char tmp[24], *p = rec;
    field(&p, tmp, sizeof tmp);
    for (int k = 0; k < V_NKIND; k++) if (!strcmp(tmp, vault_kind_name[k])) e->kind = k;
    field(&p, e->title, sizeof e->title);
    field(&p, e->user, sizeof e->user);
    field(&p, e->pass, sizeof e->pass);
    field(&p, e->url, sizeof e->url);
    field(&p, e->notes, sizeof e->notes);
    field(&p, tmp, sizeof tmp);
    e->uses = strtoul(tmp, 0, 10);
    field(&p, tmp, sizeof tmp);
    e->updated = strtoll(tmp, 0, 10);
    V.n++;
    if (!next) break;
    rec = next + 1;
  }
}

/* -------------------------------------------------------------- file io */

int vault_save(void) {
  if (!V.unlocked) return -1;
  uint8_t *plain;
  size_t n = serialize(&plain);
  if (!plain) return -2;
  if (n > (size_t)-1 - HDR - 1) n = 0;
  uint8_t *buf = malloc(HDR + n + 1);
  /* a fresh nonce every save: a repeated one under the same key would expose the vault */
  if (!buf || alm_random(buf + OFF_NONCE, 24)) {
    crypto_wipe(plain, n);
    free(plain);
    free(buf);
    return -2;
  }
  memcpy(buf, MAGIC, 6);
  put32(buf + 6, V.blocks);
  put32(buf + 10, V.passes);
  memcpy(buf + 14, V.salt, 16);
  put32(buf + OFF_LEN, (uint32_t)n);
  uint8_t ad[HDR - 16];
  make_ad(ad, buf);
  crypto_aead_lock(buf + HDR, buf + OFF_MAC, V.key, buf + OFF_NONCE, ad, sizeof ad, plain, n);
  crypto_wipe(plain, n);
  free(plain);

  char tmp[160], bak[160];
  snprintf(tmp, sizeof tmp, "%s.tmp", V.path);
  snprintf(bak, sizeof bak, "%s.bak", V.path);
  int f = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
  int ok = f >= 0 && write(f, buf, HDR + n) == (ssize_t)(HDR + n) && fsync(f) == 0;
  if (f >= 0) close(f);
  free(buf);
  if (!ok) { perror("vault write"); return -2; }
  krename(V.path, bak); /* previous generation stays as a safety copy */
  if (krename(tmp, V.path)) { perror("vault rename"); return -2; }
  return 0;
}

static int load(const char *master) {
  int f = open(V.path, O_RDONLY);
  if (f < 0) return -2;
  struct stat st;
  if (fstat(f, &st) || st.st_size < HDR || st.st_size > 64 << 20) { close(f); return -2; }
  uint8_t *buf = malloc(st.st_size + 1);
  if (!buf) { close(f); return -2; }
  ssize_t got = read(f, buf, st.st_size);
  close(f);
  if (got != st.st_size || got < HDR || memcmp(buf, MAGIC, 6)) { free(buf); return -2; }
  V.blocks = get32(buf + 6);
  V.passes = get32(buf + 10);
  uint32_t n = get32(buf + OFF_LEN);
  if (V.blocks < 8 || V.blocks > 262144 || V.passes < 1 || V.passes > 16 || HDR + (size_t)n != (size_t)got) {
    free(buf);
    return -2;
  }
  memcpy(V.salt, buf + 14, 16);
  if (derive(master)) { free(buf); return -2; }
  uint8_t ad[HDR - 16];
  make_ad(ad, buf);
  char *plain = malloc(n + 1);
  if (!plain) { crypto_wipe(V.key, 32); free(buf); return -2; }
  int bad = crypto_aead_unlock((uint8_t *)plain, buf + OFF_MAC, V.key, buf + OFF_NONCE, ad, sizeof ad, buf + HDR, n);
  free(buf);
  if (bad) {
    crypto_wipe(V.key, 32);
    free(plain);
    return -1;
  }
  plain[n] = 0;
  parse(plain);
  crypto_wipe(plain, n);
  free(plain);
  return 0;
}

/* ------------------------------------------------- brute-force throttle */

static void fail_read(int *n, long long *t) {
  char p[160];
  snprintf(p, sizeof p, "%s.fail", V.path);
  *n = 0;
  *t = 0;
  FILE *f = fopen(p, "r");
  if (f) { fscanf(f, "%d %lld", n, t); fclose(f); }
}

/* written and flushed before the guess is checked (see vault_unlock) */
static void fail_write(int n) {
  char p[160], t[168];
  snprintf(p, sizeof p, "%s.fail", V.path);
  if (!n) { unlink(p); return; }
  snprintf(t, sizeof t, "%s.tmp", p);
  int f = open(t, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  if (f < 0) return;
  char b[48];
  int k = snprintf(b, sizeof b, "%d %lld\n", n, (long long)time(0));
  int ok = write(f, b, k) == k && fsync(f) == 0;
  close(f);
  if (ok) krename(t, p);
}

int vault_fail_delay(void) {
  int n;
  long long t;
  fail_read(&n, &t);
  if (n < 3) return 0;
  long long wait = 5LL << (n - 3 > 10 ? 10 : n - 3); /* 5s, 10s, 20s … ~85 min */
  long long left = t + wait - time(0);
  return left > 0 ? (int)left : 0;
}

/* --------------------------------------------------------------- public */

int vault_create(const char *master) {
  if (alm_random(V.salt, 16)) return -2;
  V.blocks = KDF_BLOCKS;
  V.passes = KDF_PASSES;
  if (derive(master)) return -2;
  V.n = 0;
  V.unlocked = 1;
  return vault_save();
}

int vault_unlock(const char *master) {
  if (vault_fail_delay() > 0) return -3;
  /* the try counts before the answer is known: pulling the battery on a wrong
   * guess must not give the guess back */
  int n;
  long long t;
  fail_read(&n, &t);
  fail_write(n + 1);
  int r = load(master);
  if (r == 0) {
    V.unlocked = 1;
    fail_write(0);
    vault_sort();
  } else if (r != -1) fail_write(n); /* the file could not be read: not a guess */
  return r;
}

void vault_lock(void) {
  crypto_wipe(V.key, 32);
  if (V.e) crypto_wipe(V.e, sizeof(ventry_t) * V_MAX);
  V.n = 0;
  V.unlocked = 0;
}

void vault_reset(void) { /* factory reset: wipe keys in memory and delete the store */
  vault_lock();
  char p[160];
  unlink(V.path);
  snprintf(p, sizeof p, "%s.bak", V.path); unlink(p);
  snprintf(p, sizeof p, "%s.fail", V.path); unlink(p);
  snprintf(p, sizeof p, "%s.tmp", V.path); unlink(p);
}

int vault_change_master(const char *master) {
  if (!V.unlocked) return -1;
  uint8_t salt[16], old_salt[16], old_key[32];
  if (alm_random(salt, 16)) return -2;
  /* the old salt, cost and key come back if the new key cannot be made: a new salt saved
   * next to the old key would leave a vault nobody can open */
  uint32_t ob = V.blocks, op = V.passes;
  memcpy(old_salt, V.salt, 16);
  memcpy(old_key, V.key, 32);
  memcpy(V.salt, salt, 16);
  V.blocks = KDF_BLOCKS;
  V.passes = KDF_PASSES;
  int r = derive(master);
  if (!r) r = vault_save();
  if (r) {
    memcpy(V.salt, old_salt, 16);
    memcpy(V.key, old_key, 32);
    V.blocks = ob;
    V.passes = op;
  }
  crypto_wipe(old_key, 32);
  return r;
}

ventry_t *vault_add(void) {
  if (V.n >= V_MAX) return 0;
  ventry_t *e = &V.e[V.n++];
  memset(e, 0, sizeof *e);
  e->updated = time(0);
  return e;
}

void vault_delete(int i) {
  if (i < 0 || i >= V.n) return;
  memmove(&V.e[i], &V.e[i + 1], sizeof(ventry_t) * (V.n - i - 1));
  V.n--;
  crypto_wipe(&V.e[V.n], sizeof(ventry_t));
}

static int cmp(const void *a, const void *b) {
  const ventry_t *x = a, *y = b;
  if (x->uses != y->uses) return y->uses > x->uses ? 1 : -1;
  return strcasecmp(x->title, y->title);
}

void vault_sort(void) { qsort(V.e, V.n, sizeof(ventry_t), cmp); }

void vault_genpass(char *out, int len, int symbols) {
  static const char base[] = "abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
  static const char sym[] = "!@#$%^&*-_=+?";
  char set[96];
  snprintf(set, sizeof set, "%s%s", base, symbols ? sym : "");
  int m = strlen(set);
  if (len > 255) len = 255;
  for (int i = 0; i < len; i++) {
    uint8_t v;
    do {
      if (alm_random(&v, 1)) { out[0] = 0; return; } /* no password rather than a weak one */
    } while (v >= 256 - 256 % m); /* reject to avoid modulo bias */
    out[i] = set[v % m];
  }
  out[len] = 0;
}

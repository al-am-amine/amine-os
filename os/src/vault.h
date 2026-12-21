/* AL-AM-AMINE key vault: encrypted store for passwords, emails, keys and notes.
 *
 * File (little endian):
 *   "ALMV1\n" | kdf_blocks u32 | kdf_passes u32 | salt[16] | nonce[24] | mac[16] | len u32 | ciphertext[len]
 * Key   = Argon2i(master, salt, kdf_blocks KiB, kdf_passes)          (memory-hard)
 * Box   = XChaCha20-Poly1305(key, nonce, ad = header minus mac)      (authenticated)
 * Plain = records separated by RS (0x1e), fields by US (0x1f).
 */
#pragma once
#include <stdint.h>

enum { V_LOGIN, V_EMAIL, V_KEY, V_NOTE, V_CARD, V_NKIND };
extern const char *vault_kind_name[V_NKIND];

#define V_TITLE 96
#define V_USER 128
#define V_PASS 256
#define V_URL 160
#define V_NOTES 2048

typedef struct {
  int kind;
  char title[V_TITLE], user[V_USER], pass[V_PASS], url[V_URL], notes[V_NOTES];
  uint32_t uses;
  int64_t updated;
} ventry_t;

#define V_MAX 512

typedef struct {
  int unlocked;
  int n;
  ventry_t *e;            /* V_MAX entries in mlock'd memory, wiped on lock */
  uint8_t key[32], salt[16];
  uint32_t blocks, passes;
  char path[128];
} vault_t;

extern vault_t V;

void vault_init(const char *path);
int  vault_exists(void);
/* 0 ok, -1 wrong password / tampered, -2 io, -3 throttled */
int  vault_create(const char *master);
int  vault_unlock(const char *master);
int  vault_save(void);
void vault_lock(void);
void vault_reset(void);        /* erase the vault store and keys (factory reset) */
int  vault_change_master(const char *master);
ventry_t *vault_add(void);
void vault_delete(int i);
void vault_sort(void);
void vault_genpass(char *out, int len, int symbols);
int  vault_fail_delay(void);   /* seconds before the next attempt is allowed */

/* AL-AM-AMINE SD card: the whole card is one encrypted volume (dm-crypt,
 * aes-cbc-essiv:sha256) mounted at /sdcard after the owner's first unlock. */
#pragma once

enum { SD_NONE, SD_BLANK, SD_LOCKED, SD_BUSY, SD_READY, SD_ERROR };

void sd_init(void);                       /* starts the watcher thread */
int sd_state(void);
const char *sd_message(void);             /* one line for the UI */
void sd_free(long long *free_mb, long long *total_mb);
int sd_prepare_armed(void);
void sd_prepare_arm(int on);              /* erase + encrypt the card at the next unlock */
/* called by the lock (off the screen thread) with the tagged secret */
void sd_on_unlock(const char *secret);
void sd_on_new_code(const char *secret);
void sd_reset_key(void);                  /* erase the device card key (factory reset) */

/* AL-AM-AMINE lock screen: PIN / password / pattern, Argon2i-hashed, exponential back-off. */
#pragma once

void lock_init(void);   /* at boot: locked if a passcode exists, else first-run setup */
int  lock_active(void); /* the lock screen owns the display */
int  lock_sliding(void); /* unlocking animation: apps visible underneath */
void lock_now(void);    /* lock (screen off, power key, idle) */
void lock_draw(void);   /* draws + handles input while active */
int  lock_has_code(void);
void lock_reset(void);  /* erase the screen code (factory reset) */
void lock_request_wipe(void (*done)(void)); /* asks the current code, then calls done() */
int  lock_trap_sprung(void); /* 1 once after the trap opened the decoy */
enum { LOCK_PIN, LOCK_PASSWORD, LOCK_PATTERN, LOCK_KNOCK };
int  lock_type(void);
/* settings: set a new lock of this type (asks for the current one first) */
void lock_request_change(int type);

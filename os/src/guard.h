/* AL-AM-AMINE Guard: intrusion log, silent alerts to the owner, decoy session. */
#pragma once

void guard_init(void);                 /* start the background sender */
void guard_event(const char *what);    /* log an intrusion event and queue an alert */
int  guard_unseen(void);               /* events since the owner last unlocked */
void guard_seen(void);                 /* owner unlocked and saw the summary */
int  guard_total(void);                /* events in the log */
const char *guard_status(void);        /* last sender result, for Settings */
void guard_test(void);                 /* queue a test alert */
int  guard_queued(void);               /* alerts still waiting for the internet */

/* decoy: a harmless-looking phone shown instead of the real system */
int  decoy_active(void);
void decoy_start(void);
void decoy_stop(void);
void decoy_draw(void);

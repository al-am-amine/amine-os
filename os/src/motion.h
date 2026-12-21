#pragma once
/* accelerometer guard: lock when the phone falls or is snatched */
void motion_enable(int on);  /* run the sensor only while needed */
int  motion_fired(void);     /* 1 once after a fall or snatch was detected; resets */
const char *motion_reason(void);

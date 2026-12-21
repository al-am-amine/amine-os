#pragma once
/* system overlays: power menu, quick panel, brightness HUD, screenshots */
int  sysui_active(void);          /* an overlay owns the touch input */
void sysui_frame(int unlocked);   /* after the app drew: handle leftover keys, draw overlays */
extern int sysui_shot_pending;    /* save the next finished frame as a screenshot */
void sysui_take_shot(void);
int  sysui_boot_active(void);     /* first start after power-on: show the boot screen */
void sysui_boot_draw(void);

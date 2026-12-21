/* AL-AM-AMINE icon set: line icons drawn as anti-aliased signed-distance strokes. */
#pragma once
#include "gfx.h"

enum {
  IC_NONE, IC_LOCK, IC_KEYBOARD, IC_TERMINAL, IC_WIFI, IC_CHIP, IC_CAMERA, IC_FOLDER, IC_NOTE,
  IC_GEAR, IC_INFO, IC_BACK, IC_SHIELD, IC_BLUETOOTH, IC_SUN, IC_CHECK, IC_PLUS, IC_TRASH,
  IC_HOTSPOT, IC_POWER, IC_PHONE, IC_CHAT, IC_MAIL, IC_MUSIC, IC_BAG, IC_SHIFT, IC_DEL, IC_ENTER, IC_COUNT
};

/* icon id for an app name ("Vault" -> IC_LOCK ...); IC_NONE if unknown */
int icon_for(const char *app_name);
/* draw icon `id` centred at (cx,cy) inside a box `size` px wide, stroke colour c */
void icon_draw(fb_t *fb, int id, int cx, int cy, int size, uint32_t c, int alpha);

/* Haptic feedback: short, distinct taps on the phone's vibrator so touches,
 * switches, errors and boundaries are felt, not only seen. Silent when the
 * phone has no vibrator or the user turned feedback off (S.haptic). */
#pragma once

enum {
  HAP_TICK,     /* lightest: a value stepped (keyboard, segmented, slider notch) */
  HAP_TAP,      /* a button or tile was activated */
  HAP_TOGGLE,   /* a switch flipped on/off */
  HAP_LONG,     /* a long-press crossed its threshold */
  HAP_CONFIRM,  /* an action went through (saved, sent, unlocked) */
  HAP_ERROR,    /* refused: wrong code, blocked action */
  HAP_BOUND,    /* hit a limit: volume min/max, end of a list */
};

void hap(int pattern);   /* play one pattern; returns at once, never blocks the UI */
int  hap_present(void);  /* 1 if this phone has a vibrator */

# AMINE OS — branding / boot screens (what's safe to change)

Measured on-device 2026-12-21. There are THREE separate screens at power-on, from
three different layers. Only some can be made ours without brick risk.

## 1. Boot animation (the moving logo while Android loads) — SAFE, ours
- Lives at **`/product/media/bootanimation.zip`** on this device (1.97 MB stock).
- Fully replaceable. Our generator: `tools/make_bootanim.py` → a valid
  1080x2280 bootanimation.zip (STORED entries, pure Python, no deps/fonts).
- Install: push our zip to that path (perms 0644) inside our system/product
  overlay. Reversible instantly. **This is done.**

## 2. Static boot logo (the "HUAWEI" still image, very early) — RISKY
- Not a `logo` partition (none exists here). The bootloader renders it from
  **oeminfo** (p8). `splash2` (p19) is a zeroed runtime buffer, not the source.
- oeminfo ALSO holds per-unit calibration (panel/touch) and model config, so a
  blind write can soft-brick (no display/touch). We have a full oeminfo backup
  (`backup-device/partitions/oeminfo.img`), so a careful, verified logo-only
  edit is possible and reversible — but done WITH the user present to watch the
  screen, never blind. Status: deferred, not attempted.

## 3. Orange "unlocked / can't be trusted" warning text — CANNOT remove safely
- Drawn by the **signed bootloader** (xloader/fastboot), conditional on the
  unlocked state. Removing it needs either patching the Huawei-signed bootloader
  (fails secure boot → **hard brick**) or re-locking with custom AVB keys (not
  supported on this platform). So this specific text stays. It auto-dismisses
  after a few seconds into our boot animation.

## Summary
| Screen | Source | Ours? | Risk |
|---|---|---|---|
| Boot animation | /product/media/bootanimation.zip | **Yes, done** | none |
| Static logo (HUAWEI) | oeminfo (p8) | Possible | soft-brick if blind; reversible w/ backup |
| Orange unlocked text | signed bootloader | No | hard-brick to touch |

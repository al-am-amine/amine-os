# Device reverse-engineering (measured over adb root, 2026-12-21)

Done **before** any wipe so the rebuild matches the hardware and nothing bricks
it. Raw dumps live under `backup-device/re/`; partition images (not committed)
under `backup-device/partitions/`.

## Identity
- Running system: **LineageOS 21.0 / Android 14** GSI, `lineage_arm64_boN-userdebug`,
  UNOFFICIAL, built by `iceows` 2026-01-18. system SDK 34, security patch 2025-11-05.
- Vendor (unchanged Huawei): `hi6250:9/PPR1.180610.011` — **EMUI 9 / Android 9**,
  vendor patch 2018-06-19. **VNDK 28**, VINTF `target-level="3"`.
- SoC Kirin 659 (hi6250), 4 GB RAM, 64 GB, **non-A/B** (single slot).
- `adb root` works (userdebug) → full read/write backup with no downloads.

## Boot chain (critical for "custom boot")
- `kernel` partition (p31, 24 MB) is an Android boot image **v0, kernel-only**
  (`ramdisk_size=0`): raw arm64 Image ~12.98 MB, **system-as-root**. There is no
  boot ramdisk to modify — our userland must live in the **system** image.
- Kernel cmdline: `...androidboot.selinux=enforcing buildvariant=user`,
  addrs kernel@0x00480000 ramdisk@0x10400000 tags@0x07e00000, page 2048.
- `dts` (p35) is a Huawei "HSDT" DT table, not a standard FDT. `dto` (p36) is the
  DTBO. Leave both stock.
- Verified boot: `verifiedbootstate=orange`, `flash.locked=0`, vbmeta present
  (p42, 4 MB). To run our modified system, flash a vbmeta with verification
  disabled; never re-lock with custom keys (unsupported on this platform).

## Storage / encryption
- `userdata` (p59) = **f2fs**, FBE `fileencryption=aes-256-xts:aes-256-cts` +
  Huawei `sdp_encrypt`. Wiping re-encrypts fresh. 51 GB, 8.2 GB used.
- `/data/media/0` holds **1.7 GB** of the owner's personal files; 233 app data
  dirs; 7 user apps (Aptoide, APKMirror, Brave, Instagram, Termux, Telegram,
  spacedesk). These are the "old files" to back up, then wipe.
- No Magisk/KernelSU present (`/data/adb` empty).

## Partition sizes (bytes)
kernel 25,165,824 · recovery_ramdisk 33,554,432 · vbmeta 4,194,304 ·
dts 29,360,128 · dto 4,194,304 · vendor 822,083,584 · product 981,467,136 ·
cust 201,326,592 · odm 134,217,728 · system (large, p52).

## Conclusions for the rebuild (so we don't brick it)
1. **Keep the stock kernel** (hardware-proven, no source build needed now). Our
   "boot image" is a reproducible rewrap of it; real customization is in system.
2. **Our system = an A-only, VNDK-28 / target-level-3 Treble GSI** + our overlay
   (`system/overlay/`). Anything newer than the vendor can break — match level 3.
3. Flash only `kernel` / `recovery_ramdisk` / `system`; disable vbmeta verify.
   Back up (done) kernel, recovery, vbmeta, dts/dto, oeminfo, frp, nvme,
   modemnvm_*, persist, teeos, trustfirmware so any step is reversible.
4. **Never** write modem*, oeminfo, frp, teeos, trustfirmware, secure_storage,
   persist, nvme — permanent brick / IMEI loss.

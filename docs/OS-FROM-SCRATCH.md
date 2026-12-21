# al-am-amine-os — from-scratch, non-Android OS: hardware map + honest feasibility

Goal (Amine, 2026-12-21): a COMPLETE own OS named **al-am-amine-os** that flashes over and
fully replaces the current system. **Must NOT depend on Android, nor on the old phone files.**
Animated UI, more features than the old project, drive the hardware directly. Flash + brick risk
accepted (test phone). Reuse existing RE / 20-partition backup / Kali / crypto — do not redo.

## 1. Consolidated hardware (measured, this device)
- Phone: Huawei P20 lite / Nova 3e, codename **anne / huawei-anne**. Model ANE-LX2 (bootloader) / ANE-LX1 (OS).
- SoC: **HiSilicon Kirin 659 = hi6250**, 8×Cortex-A53 (4×2.36 + 4×1.7 GHz), Mali-T830 MP2 GPU.
- RAM 4 GB, storage 64 GB (eMMC, single slot, non-A/B). Screen 1080×2280, density 480. No SD use (dropped from project).
- Bootloader **USER UNLOCKED** (flash.locked=0) → it boots an unsigned kernel we flash. xloader/fastboot + TrustZone/teeos are Huawei-signed and CANNOT be replaced.
- Stock downstream kernel: **Linux 4.9.148** (Android, EMUI9). Current OS = LineageOS 21 GSI on stock kernel.
- Partitions: kernel(p31, raw arm64 Image ~13 MB, no ramdisk), recovery_ramdisk(p33, gzip ramdisk-only boot img hdr v0), system(p52), userdata(p59), vendor, dts, dtb. NEVER touch: modem*, oeminfo(p8), teeos(p24), trustfirmware(p25), nvme(p7), secure_storage(p13), persist(p16), frp(p4). 20-partition sha256 backup in backup-device/partitions/.
- Windows fastboot driver gotcha: WinUsb + DeviceInterfaceGUIDs (see memory/project-nova3e-os).
  adb gotcha (measured): when Windows binds the ADB iface (VID_12D1&PID_103A) to generic winusb.inf, adb sees nothing. Fix (admin): add MultiString `DeviceInterfaceGUIDs={f72fe0d4-cbcb-407d-8814-9ed673d0dd6b}` under that device's `Device Parameters`, then replug.

## 1b. MEASURED kernel-interface probe (2026-12-21, adb root, stock kernel) — DECIDES the OS design
Everything our non-Android userland needs is already in the stock kernel. Verified via /proc/config.gz (saved backup-device/probe/config.gz) and /dev:
- Kernel 4.9.148. Normal-boot cmdline: `skip_initramfs root=PARTUUID=f9f21f33-… init=/init console=ttyS0 androidboot.hardware=hi6250 … bootlock=unlocked userlock=unlocked verifiedbootstate=orange`. So stock Android boots **system-as-root** (skip_initramfs). To boot OUR OS: supply a boot image whose cmdline DROPS `skip_initramfs` → kernel runs our initramfs `/init` (alm-init). `console=ttyS0` is a physical UART (testpoint), not USB.
- Config: CONFIG_BLK_DEV_INITRD=y (initramfs OK), DEVTMPFS=y, FB=y, INPUT_EVDEV=y, UNIX98_PTYS=y, OVERLAY_FS=y, SQUASHFS=y, EXT4_FS=y, F2FS_FS=y, TMPFS=y, BINFMT_ELF=y. (DEVTMPFS_MOUNT not set → our init must mount /dev itself — it does.)
- **Display = fbdev**: /dev/fb0,fb1,fb2 (major 29). NO /dev/dri → no DRM/KMS. Draw via /dev/fb0 mmap. The old OS's fbdev gfx.c/ui.c port almost directly.
- **Touch = evdev** /dev/input/event4 (huawei,ts_kit). Keys: event0 hisi_gpio_key, event1 hisi_on. Fingerprint: event2. Headset: event3.
- **Audio = ALSA**: controlC0, pcmC0D0p/c … → use tinyalsa.
- **Wi-Fi**: wlan0 present + CONFIG_CFG80211=y, module cfg80211 loaded; combo chip hi1102 → drive with nl80211 + wpa_supplicant (expected to work). Modem data ifaces rmnet* exist but need the proprietary RIL → cellular calls remain out of scope.
- Honest ceiling CONFIRMED on hardware: screen + touch + keys + audio + Wi-Fi + terminal/Kali + vault/UI all drivable by our own Linux userland on the stock kernel. No calls, camera unproven.

## 2. Honest feasibility (sourced, 2026-12-21)
**"Own kernel from scratch / drive hardware by reverse-engineering the motherboard schematic": not realistic.**
Nobody writes a phone kernel from zero; every phone OS (incl. a from-scratch one) runs on the **Linux kernel**.
Bare-metal drivers for a Kirin SoC from a schematic is not achievable in any reasonable effort — the SoC has no
public register docs, and GPU/modem/camera need signed firmware + TrustZone we cannot replace.

**"Not Android at all" IS achievable — and the old al-am-amine-os already proved the model:** keep the vendor
**Linux kernel as a driver layer only**, and replace **everything above it** (init = our own PID 1, userland, UI)
with our own C. No Android init/framework/ART, no Android system/vendor userland files. That is exactly Amine's
"not Android, not old files," and it means we do NOT build or port a kernel — the hard/locked part stays stock.

Old OS (GT-S7262, armv7, kernel 3.0): ~15k lines static C. alm-init replaces Android init as PID 1; userland in
/data (updates without flashing). Features: Vault (Argon2i + XChaCha20, monocypher), lock (PIN/password/pattern/
knock + decoy intruder trap + hidden factory-reset code), BT HID keyboard, dm-crypt SD (dropped here), audio
(A2DP SBC + Wi-Fi Scream + 10-band DSP EQ), Kali chroot + 58-tool centre, VT100 terminal, Wi-Fi client+hotspot,
**framebuffer raster UI 60fps (gfx.c/ui.c, stb_truetype, Arabic RTL)**, symbol/emoji search, real power/suspend,
self-test. Reuse the portable C directly: vault/monocypher, gfx/ui/stb, term, audio DSP, lock, i18n.

**Hardware reality on Nova 3e (hi6250), honest:** we keep the stock Android **4.9.148** kernel (Kirin is locked,
not buildable from source — same as the old design keeping its vendor kernel). What our non-Android userland can
drive depends on what that kernel exposes via standard Linux interfaces — TO BE MEASURED ON DEVICE (/dev/dri or
/dev/fb0, /dev/input/event*, /dev/snd, nl80211). Expectation, pending that probe:
- Likely workable: display (DRM/KMS or fbdev), touch (evdev), USB, terminal, vault, our UI, storage.
- Maybe: Wi-Fi (nl80211 + wpa_supplicant), audio (tinyalsa/ALSA), Bluetooth (BlueZ) — chips differ from the old phone; needs their firmware, which lives in the stock /vendor (we may load firmware blobs from a kept vendor image; that is firmware, not Android userland).
- Probably never: cellular/calls (proprietary RIL/modem + TEE), camera, GPU 3D accel.
So honest ceiling = a real non-Android phone-computer: screen + touch + our animated UI + terminal + Kali + vault,
likely Wi-Fi/audio, almost certainly no calls/camera. That is far better than "boots, no drivers," because we reuse
the vendor kernel's in-kernel drivers instead of mainlining.

## 3. Realistic path (old-OS model, arm64)
Kernel: **keep stock Nova 3e kernel** (the only vendor part retained; flash our own boot = stock kernel + OUR initramfs).
From-scratch = our init + userland + UI in C, arm64 (NDK r26d here). Port deltas vs old armv7 OS: build arm64 static;
display backend fbdev→**DRM/KMS** if that is what the kernel exposes; find the touch evdev node; audio→ALSA/tinyalsa;
different Wi-Fi/BT chips. Milestones, cheapest unknowns first, each flash-tested (brick OK, test phone):
0. **Probe (no flash):** adb root → confirm /dev/dri|fb0, /dev/input, /dev/snd, nl80211, userdata block. Decides what is drivable. (device must be connected)
1. Boot OUR initramfs on the stock kernel → framebuffer "al-am-amine-os" splash (tests boot + display, the #1 unknown).
2. Our alm-init (PID 1) + minimal C userland + USB serial console.
3. Our 60fps framebuffer/DRM animated UI (reuse gfx/ui/stb, Arabic RTL).
4. Bring up touch, then Wi-Fi + audio from the stock kernel; document what works.
5. Native vault/lock (monocypher), terminal, Kali chroot, + more features. Name: al-am-amine-os.

Sources: postmarketOS hi6250 wiki; Nura wiki huawei-anne; qsardor/android_kernel_huawei_hi6250; Huawei opensource portal; LineageOS anne.

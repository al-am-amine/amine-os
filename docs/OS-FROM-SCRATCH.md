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

## 2. Honest feasibility (sourced, 2026-12-21)
**"Own kernel from scratch / drive hardware by reverse-engineering the motherboard schematic": not realistic.**
Nobody writes a phone kernel from zero; every phone OS (incl. a from-scratch one) runs on the **Linux kernel**.
Bare-metal drivers for a Kirin SoC from a schematic is not achievable in any reasonable effort — the SoC has no
public register docs, and GPU/modem/camera need signed firmware + TrustZone we cannot replace.

**"Not Android at all" IS achievable in exactly one real form: a postmarketOS-style custom Linux** — a real Linux
system with OUR own init + userland + animated UI, NOT Android, NOT using the old Android system/vendor files.
That matches Amine's constraint. BUT the hardware reality for THIS exact SoC (hi6250) is the blocker:

- postmarketOS hi6250 status today: **"Boots, no drivers."** CPU SMP / freq / idle work. **Storage, USB, display, GPU: untested.** Device package not yet in pmOS repos. A downstream-kernel port existed but is on hiatus; a mainline port (hi6250-mainline) is early.
- Realistic outcome of a non-Android Linux here: after heavy work, maybe **boot + display + touch + USB**. **Cellular/modem: almost certainly never** (proprietary, TEE-bound). **Wi-Fi, camera, GPU accel, audio: likely never** without Android's proprietary HAL blobs.
- So an honest non-Android al-am-amine-os on this phone = a **Linux tech-demo** (screen + touch + terminal + our animated UI), **not a usable daily phone** (no calls, probably no wifi/camera). Weeks of kernel/driver porting, many reflashes.

**The only way to a FULLY working phone that is "our own system" would be an AOSP-from-source ROM** — but that
is Android-based and reuses vendor files, which Amine explicitly rejected.

## 3. Realistic path (if Amine confirms the tech-demo reality)
Kernel = **ported** (downstream 4.9 Huawei GPL source, or the early hi6250-mainline), not written from scratch.
From-scratch = our **userland + init + UI**, flashed as our own boot (kernel + our initramfs) + our rootfs, no Android.
Milestones, each flash-tested, cheapest unknowns first:
1. Confirm the bootloader boots OUR kernel+initramfs at all → a framebuffer "al-am-amine-os" splash (tests the #1 unknown: display + boot). 
2. Our init + minimal Linux userland (busybox/Alpine-style) + USB serial console.
3. Our animated UI on the framebuffer/DRM (no Android, no GSI).
4. Attempt display/touch/wifi drivers from the downstream kernel; document what works.
5. Port the old project's features (vault, lock, wipe-by-code) natively; add more.

Sources: postmarketOS hi6250 wiki; Nura wiki huawei-anne; qsardor/android_kernel_huawei_hi6250; Huawei opensource portal; LineageOS anne.

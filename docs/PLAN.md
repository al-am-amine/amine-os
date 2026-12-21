# AMINE OS — build plan (Huawei Nova 3e / P20 lite, ANE, Kirin 659)

Successor to **al-am-amine-os** (GT-S7262, complete at v1.0.0). Same goals, far
stronger hardware: a pocket device with an encrypted vault, a hard lock,
wipe-by-code (duress), and our own system identity — not stock, not the old
iceows GSI.

## Device (measured 2026-12-20/21 over fastboot + adb)
- Bootloader reports **ANE-LX2**; running system reports **ANE-LX1** (a Treble GSI
  flashed over Huawei vendor). SoC **Kirin 659 (hi6250)**, 4 GB RAM, 64 GB.
- Bootloader **USER UNLOCKED**, `ro.boot.flash.locked=0`, `verifiedbootstate=orange`
  → **fastboot flash works.** (`getvar all` and some `oem` cmds are blocked by
  Huawei; that is normal and not a real lock.) FRP "FB LockState: LOCKED" does
  not block flashing here because the bootloader is already user-unlocked.
- Currently boots **LineageOS 21 / Android 14 GSI** (`lineage_arm64_boN`, iceows
  2026-01-18) on the stock kernel. No root (`su` absent). Non-A/B (single slot).
- Was stuck in fastboot because of `rescue_enter_recovery -> need all image
  flashed!` (an incomplete-flash flag); it now boots again after the user
  re-enabled it from the system.

## Partitions (replace vs never-touch)
Replace for our OS: `kernel` (p31, the boot slot), `recovery_ramdisk` (p33),
`system` (p52). Wipe: `userdata` (p59).
**Never touch** (permanent-brick / IMEI / DRM): `modem*`, `modemnvm_*`,
`oeminfo` (p8), `frp` (p4), `teeos` (p24), `trustfirmware` (p25),
`secure_storage` (p13), `persist` (p16), `fw_*`, `sensorhub`, `nvme` (p7).

## Strategy — layered, reversible
We do NOT compile a full AOSP ROM from source on this PC (infeasible: no Linux
toolchain here, downloads gated, shared gaming machine). Instead, our "own
version, not original" is built in safe layers, each flashable and reversible:

1. **Our boot** (`build/build-boot.ps1`): take the device's known-good kernel
   binary (stock `KERNEL.img`, same SoC — like the old project kept the stock
   kernel) and rebuild the boot image with **our ramdisk overlay + branding**.
   Low brick risk, fully reversible via `restore-stock.ps1`.
2. **Our system**: a GSI base (AOSP/LineageOS 14, Treble) + our **system overlay**
   (`system/overlay/`): our init service, branding props, boot animation, and
   our privileged apps (vault, guard). Flashed to `system`. This replaces the
   iceows build with ours. Reversible.
3. **Our userland features** (`system/overlay/bin`, `system/apps`):
   - **Vault**: encrypted container, Argon2id + XChaCha20-Poly1305 (port the old
     project's Monocypher design into an Android app + native lib).
   - **Lock**: native lockscreen + anti-theft; duress PIN support.
   - **Wipe-by-code**: a configured duress code triggers a protected `--wipe_data`
     (see `system/overlay/bin/amine-init.sh` → `wipe_check`, guard-railed so no
     stray value can wipe).
4. **Dev vs release builds**: `build-boot.ps1` + a future `build-system.ps1`
   produce `*-dev` (verity/verification disabled, debuggable) and `*-release`
   (signed overlay, locked-down props). Mirrors the old project's two-build model.

## Safety model (why nothing is flashed while the user sleeps)
A bad flash on a single-slot phone = bootloop until someone reflashes. So:
- Stage **stock fallback images** first (`firmware-stock/KERNEL.img` etc.).
- `flash-boot.ps1` **refuses** to flash unless the fallback is present.
- `restore-stock.ps1` reflashes stock boot/recovery/system in one command.
- Only replaceable partitions are ever written. Modem/TZ/oeminfo are never touched.

## Phases / status
- [x] Device fully profiled (fastboot + adb).
- [x] Toolchain, no-deps: `tools/bootimg.py`, `tools/cpio_ramdisk.py`,
      `tools/split_updateapp.py` — all with passing self-tests.
- [x] Our boot ramdisk overlay + system overlay (init service, branding,
      wipe-by-code watcher) authored.
- [x] Build + flash + restore scripts with safety rails.
- [ ] **Needs download (morning, user present to allow):** stock ANE-LX1 C432
      firmware → extract `KERNEL.img`/`RECOVERY_RAMDISK.img`/`SYSTEM.img`;
      a Treble GSI for the new system base. See `docs/MORNING.md`.
- [ ] Build `amine-boot.img`, flash, verify boot, confirm branding.
- [ ] Build our system overlay onto GSI, flash `system`, wipe `userdata`.
- [ ] Vault / lock native libs (needs Android NDK — cloud build job).

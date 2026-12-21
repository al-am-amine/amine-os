# Morning run sheet (do these together, phone present)

Everything that risks the phone was left for when you're awake. Overnight work:
repo + all tooling (self-tested) + our boot/system overlay + safe build/flash
scripts. What remains needs one or two downloads that the auto-mode check blocked
while you slept — allow them when prompted.

## 0. Phone state
Phone boots the old GSI now. Keep it on adb (`adb devices` should show it).

## 1. Fallback & base — ALREADY CAPTURED from the device (no download)
`adb root` worked, so `backup-device/partitions/` holds the real kernel, recovery,
vbmeta, dts/dto and the identity partitions, all sha256'd. Our boot builds from
this and restores from it. Stock firmware is only needed later for a clean
`system`/`vendor` reset. Legacy stock-firmware route below (optional):

### (optional) stock firmware route
Download stock firmware **ANE-LX1 C432** (or your exact C-version) UPDATE.APP,
put it at `firmware-stock\UPDATE.APP`, then:
```
python tools\split_updateapp.py firmware-stock\UPDATE.APP firmware-stock KERNEL RECOVERY_RAMDISK RAMDISK SYSTEM VENDOR
```
This yields `firmware-stock\KERNEL.img` etc. (the recovery images our flash
scripts require as a fallback). If `split_updateapp.py` reports "no entries /
lz4-wrapped", the UPDATE.APP is lz4-packed — say so and I'll add the unwrap.

## 2. Build our boot
```
powershell -ExecutionPolicy Bypass -File build\build-boot.ps1
```
→ `build\out\amine-boot.img` (our ramdisk + branding on the stock kernel).

## 3. Backup what we can, then flash our boot
```
adb reboot bootloader
powershell -ExecutionPolicy Bypass -File scripts\flash-boot.ps1
```
It verifies the fallback exists, confirms unlock, flashes ONLY `kernel`, reboots.
Watch the phone. Bootloop? → `scripts\restore-stock.ps1` brings stock back.

## 4. Our system (replaces the old GSI)
Needs a GSI base + our overlay baked in (next build script). We'll pick the GSI
and I'll produce `build-system.ps1`, then flash `system` and wipe `userdata`.

## 5. Vault / lock / wipe-by-code native parts
Need the Android NDK (a download). We'll either allow it here or run the compile
as a cloud job and pull the artifact; flashing stays on this PC.

## Downloads the auto-mode check blocked overnight (allow when asked)
- stock ANE-LX1 firmware (fallback + base kernel)
- a Treble GSI image (new system base)
- Android NDK / SDK platform-tools extras (for the native vault/lock apps)

#!/usr/bin/env bash
# Build the al-am-amine-os recovery-slot boot image: stock kernel + OUR ramdisk.
# Boot chain: /init (alm-init, freestanding PID1) -> /alm-splash (animated boot)
# -> execs /alm-shell (the launcher + apps). Flashed to the recovery_ramdisk
# partition so normal boot (system-as-root) stays untouched and restorable.
# Run from repo root. Fonts come from os/res/fonts (see os/pull-fonts.sh).
set -euo pipefail

STOCK=backup-device/partitions/recovery_ramdisk.img
META=scratch_rr                       # unpacked stock header dir (bootimg.meta)
FONTS=os/res/fonts

[ -f "$FONTS/Roboto-Regular.ttf" ] || { echo "missing $FONTS/*.ttf -- run os/pull-fonts.sh" >&2; exit 1; }

bash os/build.sh                      # alm-init + alm-splash + alm-shell + alm-audio

# 1. stage ramdisk (tmpfs root: /res and /data are writable at runtime)
rm -rf os/out/ramdisk
mkdir -p os/out/ramdisk/dev/pts os/out/ramdisk/proc os/out/ramdisk/sys \
         os/out/ramdisk/res/fonts os/out/ramdisk/data/alm
cp os/out/alm-init   os/out/ramdisk/init
cp os/out/alm-splash os/out/ramdisk/alm-splash
cp os/out/alm-shell  os/out/ramdisk/alm-shell
cp "$FONTS"/Roboto-Regular.ttf "$FONTS"/Roboto-Light.ttf "$FONTS"/DroidSansMono.ttf \
         os/out/ramdisk/res/fonts/

# Dev USB-adb channel -- DEBUG IMAGES ONLY (ALMDBG=1). Release images ship no
# alm-usbd and no adbd, so alm-init's fork of /alm-usbd just fails harmlessly.
# adbd runs in its secure default and only authorises keys in /adb_keys (the
# host key), so the channel is key-gated, not open. The build fails if that key
# is absent, rather than shipping an unauthenticated adb.
if [ -n "${ALMDBG:-}" ]; then
  ADB=scratch_rr/adb
  [ -f "$ADB/system/bin/adbd" ] || { echo "ALMDBG set but $ADB missing -- run the extractor" >&2; exit 1; }
  KEY="$HOME/.android/adbkey.pub"
  [ -f "$KEY" ] || { echo "ALMDBG set but $KEY missing -- adb would be unauthenticated; refusing" >&2; exit 1; }
  cp os/out/alm-usbd os/out/ramdisk/alm-usbd
  mkdir -p os/out/ramdisk/system/bin os/out/ramdisk/system/lib64 \
           os/out/ramdisk/config os/out/ramdisk/dev/usb-ffs
  cp "$ADB"/system/bin/adbd "$ADB"/system/bin/linker64 os/out/ramdisk/system/bin/
  cp "$ADB"/system/lib64/*.so os/out/ramdisk/system/lib64/
  cp "$KEY" os/out/ramdisk/adb_keys
fi

[ -n "${ALMDBG:-}" ] && : > os/out/ramdisk/res/almdbg   # on-screen input diagnostic

# 2. pack newc cpio.gz (init + *.sh auto 0755; our binaries need +x too)
python tools/cpio_ramdisk.py pack os/out/ramdisk os/out/ramdisk.new

# 3. stock recovery header (kernel_sz=0, addrs, page_size, cmdline)
[ -f "$META/bootimg.meta" ] || python tools/bootimg.py unpack "$STOCK" "$META"
: > "$META/kernel.img"                # empty kernel -> ramdisk-only, like stock
cp os/out/ramdisk.new "$META/ramdisk.new"

# 4. repack boot image (hdr v0, matches stock recovery format)
python tools/bootimg.py repack "$META" os/out/recovery-amine.img
echo "[mkimage] -> os/out/recovery-amine.img"

# Flash:   adb push os/out/recovery-amine.img /data/local/tmp/ && \
#          adb shell dd if=/data/local/tmp/recovery-amine.img of=/dev/block/by-name/recovery_ramdisk
# Restore: adb shell dd if=<stock recovery_ramdisk.img> of=/dev/block/by-name/recovery_ramdisk
# Boot:    adb reboot recovery     (Power-hold returns to the untouched normal system)

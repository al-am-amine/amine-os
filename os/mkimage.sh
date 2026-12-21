#!/usr/bin/env bash
# Build the al-am-amine-os recovery-slot boot image: stock kernel + OUR ramdisk
# (alm-init as /init). Flashed to the recovery_ramdisk partition so normal boot
# (system-as-root) stays untouched and restorable. Run from repo root after
# os/build.sh. Needs the stock recovery header unpacked once into scratch_rr/.
set -euo pipefail

STOCK=backup-device/partitions/recovery_ramdisk.img
META=scratch_rr                       # unpacked stock header dir (bootimg.meta)

bash os/build.sh                      # compile alm-init (freestanding PID1)

# compile the animated boot UI (arm64 static bionic, reuses gfx/logo/splash)
NDK=tools/sdk/ndk/26.3.11579264/toolchains/llvm/prebuilt/windows-x86_64/bin
"$NDK/clang.exe" --target=aarch64-linux-android21 -O2 -static -Wall -Wno-unused-function \
	-Ios/ui os/boot/splash.c os/ui/gfx.c os/ui/logo.c -o os/out/alm-splash -lm
"$NDK/llvm-strip.exe" os/out/alm-splash

# 1. stage ramdisk: /init (mounts, execs splash) + /alm-splash + mountpoints
rm -rf os/out/ramdisk
mkdir -p os/out/ramdisk/dev/pts os/out/ramdisk/proc os/out/ramdisk/sys os/out/ramdisk/res/fonts
cp os/out/alm-init os/out/ramdisk/init
cp os/out/alm-splash os/out/ramdisk/alm-splash

# 2. pack newc cpio.gz
python tools/cpio_ramdisk.py pack os/out/ramdisk os/out/ramdisk.new

# 3. ensure we have the stock recovery header (kernel_sz=0, addrs, page_size, cmdline)
if [ ! -f "$META/bootimg.meta" ]; then
	python tools/bootimg.py unpack "$STOCK" "$META"
fi
: > "$META/kernel.img"                # empty kernel -> ramdisk-only, like stock
cp os/out/ramdisk.new "$META/ramdisk.new"

# 4. repack boot image (hdr v0, matches stock recovery format)
python tools/bootimg.py repack "$META" os/out/recovery-amine.img
echo "[mkimage] -> os/out/recovery-amine.img"

# Flash:   adb push os/out/recovery-amine.img /data/local/tmp/ && \
#          adb shell dd if=/data/local/tmp/recovery-amine.img of=/dev/block/by-name/recovery_ramdisk
# Restore: adb shell dd if=<stock recovery_ramdisk.img> of=/dev/block/by-name/recovery_ramdisk
# Boot:    adb reboot recovery     (Power-hold returns to the untouched normal system)

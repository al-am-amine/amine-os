#!/usr/bin/env bash
# Build al-am-amine-os userland for Nova 3e (arm64, hi6250).
#   os/init/alm-init  — freestanding PID1 (no libc): mounts, execs the UI
#   os/out/alm-splash — animated boot screen (arm64 static bionic, gfx/logo)
#   os/out/alm-shell  — full launcher + apps (ported from the old al-am-amine-os)
# Usage: bash os/build.sh [init|splash|shell]   (default: all). Run from repo root.
set -euo pipefail

NDK="tools/sdk/ndk/26.3.11579264/toolchains/llvm/prebuilt/windows-x86_64/bin"
CLANG="$NDK/clang.exe"
STRIP="$NDK/llvm-strip.exe"
mkdir -p os/out

# arm64 static bionic: self-contained, runs on the stock 4.9 kernel without /system.
# -fno-emulated-tls: real PT_TLS so the aligned pad in gfx.c/audiod.c raises its
# alignment to 64, which arm64 bionic's static-exe loader requires (else aborts).
CFLAGS="--target=aarch64-linux-android21 -O2 -static -fno-emulated-tls -Wall -Wno-unused-function -Ios/src"
MONO=os/third_party/monocypher/monocypher.c
SHELL_SRC="os/src/shell.c os/src/ui.c os/src/apps.c os/src/gfx.c os/src/vault.c os/src/vault_app.c
  os/src/hid.c os/src/lock.c os/src/settings.c os/src/settings_app.c os/src/term.c os/src/kbd_app.c
  os/src/wifi.c os/src/net_app.c os/src/files_app.c os/src/bt.c os/src/logo.c os/src/icons.c
  os/src/guard.c os/src/decoy.c os/src/sysui.c os/src/motion.c os/src/symbols_app.c os/src/unidb.c
  os/src/sd.c os/src/power.c os/src/audio_app.c os/src/kali_app.c os/src/selftest_ui.c
  os/src/i18n.c os/src/lang_ar.c os/src/haptics.c $MONO"

want="${1:-all}"

if [ "$want" = all ] || [ "$want" = init ]; then
  echo "[build] alm-init (freestanding PID1)"
  "$CLANG" --target=aarch64-linux-android21 -nostdlib -static -ffreestanding -Os \
    -Wall -Wextra -fno-stack-protector -fno-builtin -e _start \
    os/init/alm-init.c -o os/out/alm-init
  "$STRIP" os/out/alm-init
fi
if [ "$want" = all ] || [ "$want" = splash ]; then
  echo "[build] alm-splash (animated boot)"
  # shellcheck disable=SC2086
  "$CLANG" $CFLAGS os/src/splash.c os/src/gfx.c os/src/logo.c -o os/out/alm-splash -lm
  "$STRIP" os/out/alm-splash
fi
if [ "$want" = all ] || [ "$want" = shell ]; then
  echo "[build] alm-shell (launcher + apps)"
  # shellcheck disable=SC2086
  "$CLANG" $CFLAGS $SHELL_SRC -o os/out/alm-shell -lm
  "$STRIP" os/out/alm-shell
fi
if [ "$want" = all ] || [ "$want" = usbd ]; then
  echo "[build] alm-usbd (USB adb bring-up for dev)"
  # shellcheck disable=SC2086
  "$CLANG" $CFLAGS os/init/alm-usbd.c -o os/out/alm-usbd
  "$STRIP" os/out/alm-usbd
fi
if [ "$want" = all ] || [ "$want" = audio ]; then
  echo "[build] alm-audio (A2DP + DSP daemon)"
  AUDIO_SRC="os/src/audio/audiod.c os/src/audio/a2dp.c os/src/audio/sbc.c os/src/audio/net.c os/src/audio/dsp.c os/src/audio/out.c os/src/power.c"
  # shellcheck disable=SC2086
  "$CLANG" ${CFLAGS/-O2/-O3} $AUDIO_SRC -o os/out/alm-audio -lm
  "$STRIP" os/out/alm-audio
fi
ls -la os/out/ | grep -E 'alm-(init|splash|shell)$' || true
echo "[build] done -> os/out/"

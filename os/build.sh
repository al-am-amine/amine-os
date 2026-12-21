#!/usr/bin/env bash
# Build al-am-amine-os userland. Freestanding aarch64, no libc, no Android.
# Usage: bash os/build.sh   (run from repo root)
set -euo pipefail

NDK="tools/sdk/ndk/26.3.11579264/toolchains/llvm/prebuilt/windows-x86_64/bin"
CLANG="$NDK/clang.exe"
STRIP="$NDK/llvm-strip.exe"

CFLAGS="-target aarch64-linux-android21 -nostdlib -static -ffreestanding -Os
	-Wall -Wextra -fno-stack-protector -fno-builtin -e _start"

mkdir -p os/out

echo "[build] alm-init (stage1 PID1)"
# shellcheck disable=SC2086
"$CLANG" $CFLAGS os/init/alm-init.c -o os/out/alm-init
"$STRIP" os/out/alm-init
file os/out/alm-init

echo "[build] done -> os/out/"

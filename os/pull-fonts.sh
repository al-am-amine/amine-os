#!/usr/bin/env bash
# Populate os/res/fonts from the connected device (adb). The Nova 3e ships
# Roboto-Regular and DroidSansMono but no Roboto-Light, so Regular stands in
# for Light. Fonts are Apache-2.0 (Roboto/Droid); kept out of git.
set -euo pipefail
export MSYS2_ARG_CONV_EXCL="*"          # keep /system/... paths intact under Git Bash
mkdir -p os/res/fonts
adb pull /system/fonts/Roboto-Regular.ttf os/res/fonts/Roboto-Regular.ttf
adb pull /system/fonts/DroidSansMono.ttf  os/res/fonts/DroidSansMono.ttf
cp os/res/fonts/Roboto-Regular.ttf os/res/fonts/Roboto-Light.ttf
echo "[pull-fonts] os/res/fonts ready"

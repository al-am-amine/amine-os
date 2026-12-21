#!/usr/bin/env bash
# Build the AMINE OS app APK WITHOUT Gradle: aapt2 -> javac -> d8 -> zipalign
# -> apksigner. Java-only (no Kotlin download). Debug-signed for dev installs.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SDK="$ROOT/tools/sdk"
BT="$SDK/build-tools/34.0.0"
AJAR="$SDK/platforms/android-34/android.jar"
JAVA_HOME="${JAVA_HOME:-/c/Program Files/Microsoft/jdk-17.0.21.21-hotspot}"
JC="$JAVA_HOME/bin/javac"
APP="$ROOT/app"; OUT="$ROOT/build/app-out"; rm -rf "$OUT"; mkdir -p "$OUT/gen" "$OUT/obj" "$OUT/apk"

echo "1/6 aapt2 compile resources"
"$BT/aapt2.exe" compile --dir "$APP/res" -o "$OUT/res.zip"

echo "2/6 aapt2 link"
"$BT/aapt2.exe" link -o "$OUT/base.apk" -I "$AJAR" \
  --manifest "$APP/AndroidManifest.xml" \
  --java "$OUT/gen" "$OUT/res.zip" --auto-add-overlay

echo "3/6 javac"
find "$APP/src" "$OUT/gen" -name '*.java' | while read -r f; do cygpath -w "$f"; done > "$OUT/srcs.txt"
AJAR_W=$(cygpath -w "$AJAR"); OBJ_W=$(cygpath -w "$OUT/obj")
"$JC" -source 17 -target 17 -cp "$AJAR_W" -d "$OBJ_W" @"$(cygpath -w "$OUT/srcs.txt")"

echo "4/6 d8 -> dex"
CLASSES=$(find "$OUT/obj" -name '*.class')
"$BT/d8.bat" --min-api 28 --output "$OUT" $CLASSES --lib "$AJAR"

echo "5/6 package dex into apk + zipalign"
cp "$OUT/base.apk" "$OUT/amine-os-unsigned.apk"
( cd "$OUT" && "$JAVA_HOME/bin/jar" uf amine-os-unsigned.apk classes.dex )
"$BT/zipalign.exe" -f 4 "$OUT/amine-os-unsigned.apk" "$OUT/amine-os-aligned.apk"

echo "6/6 sign (debug key)"
KS="$ROOT/build/debug.keystore"
if [ ! -f "$KS" ]; then
  "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KS" -storepass android -keypass android \
    -alias amine -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=AMINE OS" >/dev/null 2>&1
fi
"$BT/apksigner.bat" sign --ks "$KS" --ks-pass pass:android --key-pass pass:android \
  --out "$ROOT/build/out/amine-os.apk" "$OUT/amine-os-aligned.apk"
"$BT/apksigner.bat" verify "$ROOT/build/out/amine-os.apk" && echo "OK: build/out/amine-os.apk"

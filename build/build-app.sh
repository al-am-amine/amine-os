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

echo "2b/6 NDK compile libamineterm.so (arm64)"
NDK=$(ls -d "$SDK"/ndk/*/ 2>/dev/null | head -1)
CC=$(ls "$NDK"toolchains/llvm/prebuilt/*/bin/aarch64-linux-android28-clang 2>/dev/null | head -1)
mkdir -p "$OUT/lib/arm64-v8a"
"$CC" -shared -fPIC -O2 -o "$OUT/lib/arm64-v8a/libamineterm.so" "$APP/jni/term.c" -llog

echo "3/6 javac"
find "$APP/src" "$OUT/gen" -name '*.java' | while read -r f; do cygpath -w "$f"; done > "$OUT/srcs.txt"
AJAR_W=$(cygpath -w "$AJAR"); OBJ_W=$(cygpath -w "$OUT/obj")
# -g:none strips debug attrs: build-tools 34 d8 (8.2.2-dev) NPEs on their null
# source/line strings when dexing inner classes. No debug info in release dex.
"$JC" -g:none -source 17 -target 17 -cp "$AJAR_W" -d "$OBJ_W" @"$(cygpath -w "$OUT/srcs.txt")"

echo "4/6 d8 -> dex"
# Run d8 via its jar under JAVA_HOME (JDK 17). d8.bat picks `java` from PATH
# (here JDK 21), under which d8 8.2.2-dev NPEs while dexing. JDK 17 is fine.
CJARW=$(cygpath -w "$OUT/classes.jar")
( cd "$OUT/obj" && "$JAVA_HOME/bin/jar" cf "$CJARW" . )
"$JAVA_HOME/bin/java" -cp "$(cygpath -w "$BT/lib/d8.jar")" com.android.tools.r8.D8 \
  --min-api 28 --output "$(cygpath -w "$OUT")" "$CJARW" --lib "$AJAR_W"

echo "5/6 package dex into apk + zipalign"
cp "$OUT/base.apk" "$OUT/amine-os-unsigned.apk"
( cd "$OUT" && "$JAVA_HOME/bin/jar" uf amine-os-unsigned.apk classes.dex && "$JAVA_HOME/bin/jar" uf amine-os-unsigned.apk lib/arm64-v8a/libamineterm.so )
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

#!/usr/bin/env bash
# Build the temporary M0 probe APK on Windows (Git Bash) or Linux.
# Requires Android SDK build-tools + platform android-36 and JDK 17+.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PROBE="$ROOT/android/probe"
OUT="$ROOT/android/out"
SDK="${ANDROID_HOME:-$HOME/Android/Sdk}"
if [[ ! -d "$SDK" && -d "$HOME/AppData/Local/Android/Sdk" ]]; then
    SDK="$HOME/AppData/Local/Android/Sdk"
fi
BUILD_TOOLS="${ANDROID_BUILD_TOOLS:-$SDK/build-tools/37.0.0}"
ANDROID_JAR="${ANDROID_JAR:-$SDK/platforms/android-36/android.jar}"
JDK="${JDK_HOME:-/c/Program Files/Java/jdk-17}"
if [[ ! -x "$JDK/bin/javac" ]]; then
    JDK="${JAVA_HOME:-/c/Program Files/Java/jdk-17}"
fi
JAVAC="$JDK/bin/javac"
JAVA="$JDK/bin/java"
KEYTOOL="$JDK/bin/keytool"
PYTHON="${PYTHON:-python}"
SDL_JAVA="${SDL_JAVA:-$ROOT/subprojects/SDL2-2.28.1/android-project/app/src/main/java/org/libsdl/mkxp}"
OUT_DIR="${1:-$PROBE/build}"

if [[ ! -f "$OUT/libs/arm64-v8a/libmkxp-z.so" || ! -f "$OUT/libs/arm64-v8a/libSDL2_mkxp.so" ]]; then
    echo "Missing native libraries in $OUT/libs/arm64-v8a" >&2
    exit 1
fi

rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/classes" "$OUT_DIR/gen" "$OUT_DIR/dex" "$OUT_DIR/apk/lib/arm64-v8a" "$OUT_DIR/assets"
cp -R "$PROBE/assets/." "$OUT_DIR/assets/"
mkdir -p "$OUT_DIR/assets/fixtures"
cp -R "$PROBE/fixtures/." "$OUT_DIR/assets/fixtures/"

# Compile resources.
"$BUILD_TOOLS/aapt2.exe" compile --dir "$PROBE/res" -o "$OUT_DIR/res.zip"
"$BUILD_TOOLS/aapt2.exe" link \
    -o "$OUT_DIR/unsigned.apk" \
    -I "$ANDROID_JAR" \
    --manifest "$PROBE/AndroidManifest.xml" \
    "$OUT_DIR/res.zip" \
    -A "$OUT_DIR/assets" \
    --java "$OUT_DIR/gen" \
    --min-sdk-version 26 \
    --target-sdk-version 36 \
    --version-code 1 --version-name m0-probe

# Compile Java sources (probe Activity + official SDL2 Java backend).
JAVA_FILES=$(find "$PROBE/java" "$SDL_JAVA" "$OUT_DIR/gen" -name '*.java')
"$JAVAC" --release 17 -cp "$ANDROID_JAR" -d "$OUT_DIR/classes" $JAVA_FILES

# Dex classes.
CLASS_FILES=$(find "$OUT_DIR/classes" -name '*.class')
"$JAVA" -cp "$BUILD_TOOLS/lib/d8.jar" com.android.tools.r8.D8 \
    --min-api 26 --lib "$ANDROID_JAR" --output "$OUT_DIR/dex" $CLASS_FILES

cp "$OUT_DIR/unsigned.apk" "$OUT_DIR/apk/probe-unaligned.apk"
cp "$OUT_DIR/dex/classes.dex" "$OUT_DIR/apk/classes.dex"
cp "$OUT/libs/arm64-v8a/libSDL2_mkxp.so" "$OUT_DIR/apk/lib/arm64-v8a/libSDL2_mkxp.so"
cp "$OUT/libs/arm64-v8a/libmkxp-z.so" "$OUT_DIR/apk/lib/arm64-v8a/libmkxp-z.so"
EXTRA_LIBS=""
if [[ -f "$OUT/libs/arm64-v8a/libc++_shared.so" ]]; then
    cp "$OUT/libs/arm64-v8a/libc++_shared.so" "$OUT_DIR/apk/lib/arm64-v8a/libc++_shared.so"
    EXTRA_LIBS="lib/arm64-v8a/libc++_shared.so"
fi

# Add dex + native libs to the APK.
"$PYTHON" - "$OUT_DIR/apk/probe-unaligned.apk" "$OUT_DIR/apk" "$EXTRA_LIBS" <<'PY'
import os, sys, zipfile
apk, root, extra = sys.argv[1], sys.argv[2], sys.argv[3]
rels = ['classes.dex', 'lib/arm64-v8a/libSDL2_mkxp.so', 'lib/arm64-v8a/libmkxp-z.so']
if extra:
    rels.append(extra)
with zipfile.ZipFile(apk, 'a', zipfile.ZIP_DEFLATED) as z:
    for rel in rels:
        z.write(os.path.join(root, rel), rel)
PY

"$BUILD_TOOLS/zipalign.exe" -f 4 "$OUT_DIR/apk/probe-unaligned.apk" "$OUT_DIR/probe-aligned.apk"

KS="$OUT_DIR/debug.keystore"
if [[ ! -f "$KS" ]]; then
    "$KEYTOOL" -genkeypair -keystore "$KS" -alias debug -keyalg RSA -keysize 2048 \
        -validity 10000 -storepass android -keypass android -dname "CN=MkxpProbe"
fi
"$JAVA" -jar "$BUILD_TOOLS/lib/apksigner.jar" sign \
    --ks "$KS" --ks-pass pass:android --key-pass pass:android \
    --out "$OUT_DIR/mkxpprobe.apk" "$OUT_DIR/probe-aligned.apk"
"$JAVA" -jar "$BUILD_TOOLS/lib/apksigner.jar" verify "$OUT_DIR/mkxpprobe.apk"
echo "Built $OUT_DIR/mkxpprobe.apk"

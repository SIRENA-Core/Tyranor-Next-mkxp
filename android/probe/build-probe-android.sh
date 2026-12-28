#!/usr/bin/env bash
# Build the minimal mkxp-z SDL2 backend probe for Android arm64-v8a API 26.
# This script builds native libraries and, when javac + android.jar are
# available, compiles the Java backend/Activity. It does not publish an APK.
#
# Environment:
#   ANDROID_NDK_HOME   NDK r30 root (defaults to $HOME/android-ndk-r30 or the SDK ndk dir)
#   MKXP_SDL2_CACHE    persistent cache/build root (defaults to <repo>/build/sdl2-cache)
#   ANDROID_JAR        android.jar path (for Java compilation; auto-detected if unset)
#   JAVAC              javac executable (defaults to javac on PATH)
#   JOBS               parallel jobs
#   REBUILD_SDL2=1     rebuild libSDL2_mkxp.so before the probe
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
# shellcheck source=android/sdl2/verify-artifacts.sh
source "$REPO_ROOT/android/sdl2/verify-artifacts.sh"
CACHE_DIR="${MKXP_SDL2_CACHE:-$REPO_ROOT/build/sdl2-cache}"
export MKXP_SDL2_CACHE="$CACHE_DIR"
EXPECTED_NDK_REVISION="30.0.16248370"
ANDROID_ABI="arm64-v8a"
ANDROID_API="26"
PROBE_SRC="$SCRIPT_DIR/app/src/main/jni"
PROBE_JAVA_SRC="$SCRIPT_DIR/app/src/main/java"
SDL2_INCLUDE="$CACHE_DIR/src/SDL2-2.28.1/include"
SDL2_SO="$CACHE_DIR/out/sdl2/$ANDROID_ABI/libSDL2_mkxp.so"
PROBE_BUILD="$CACHE_DIR/build/probe"
PROBE_OUT="$CACHE_DIR/out/probe"

log() { printf '[sdl2-probe] %s\n' "$*"; }
die() { printf '[sdl2-probe] ERROR: %s\n' "$*" >&2; exit 1; }

if [ -z "${ANDROID_NDK_HOME:-}" ]; then
    for candidate in \
        "$HOME/android-ndk-r30" \
        "${ANDROID_HOME:-}/ndk/${EXPECTED_NDK_REVISION}" \
        "${ANDROID_SDK_ROOT:-}/ndk/${EXPECTED_NDK_REVISION}"; do
        if [ -n "$candidate" ] && [ -x "$candidate/ndk-build" ]; then
            ANDROID_NDK_HOME="$candidate"
            break
        fi
    done
fi
[ -n "${ANDROID_NDK_HOME:-}" ] && [ -x "$ANDROID_NDK_HOME/ndk-build" ] || \
    die "ANDROID_NDK_HOME is not set to an NDK root containing ndk-build (need ${EXPECTED_NDK_REVISION})"
NDK_REVISION="$(sed -n 's/^Pkg.Revision = //p' "$ANDROID_NDK_HOME/source.properties" 2>/dev/null | head -1)"
[ "$NDK_REVISION" = "$EXPECTED_NDK_REVISION" ] || \
    die "NDK revision mismatch: expected ${EXPECTED_NDK_REVISION}, got '${NDK_REVISION}' at ${ANDROID_NDK_HOME}"

if [ "${REBUILD_SDL2:-0}" = "1" ] || [ ! -f "$SDL2_SO" ] || [ ! -d "$SDL2_INCLUDE" ]; then
    log "building SDL2_mkxp first"
    "$REPO_ROOT/android/sdl2/build-sdl2-android.sh"
fi

command -v cmake >/dev/null 2>&1 || die "cmake not found on PATH"
command -v ninja >/dev/null 2>&1 || die "ninja not found on PATH"

rm -rf "$PROBE_BUILD"
mkdir -p "$PROBE_BUILD" "$PROBE_OUT/$ANDROID_ABI"
JOBS_VALUE="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
log "cmake configure probe (NDK=$NDK_REVISION ABI=$ANDROID_ABI API=$ANDROID_API)"
cmake -S "$PROBE_SRC" -B "$PROBE_BUILD" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI="$ANDROID_ABI" \
    -DANDROID_PLATFORM="android-${ANDROID_API}" \
    -DANDROID_NDK="$ANDROID_NDK_HOME" \
    -DCMAKE_BUILD_TYPE=Release \
    -DSDL2_MKXP_INCLUDE_DIR="$SDL2_INCLUDE" \
    -DSDL2_MKXP_LIBRARY="$SDL2_SO"
cmake --build "$PROBE_BUILD" -j"$JOBS_VALUE"
cp "$PROBE_BUILD/libsdl2_probe.so" "$PROBE_OUT/$ANDROID_ABI/libsdl2_probe.so"
log "built $PROBE_OUT/$ANDROID_ABI/libsdl2_probe.so"

mkxp_find_ndk_elf_tools "$ANDROID_NDK_HOME" || die "NDK llvm-readelf/llvm-nm unavailable"
READELF="$MKXP_READELF"
NM="$MKXP_NM"
# Fail closed on both the SDL2 input library and the linked probe.
mkxp_verify_no_legacy_sdl2_file "$CACHE_DIR/out/sdl2/$ANDROID_ABI" || die "legacy libSDL2.so found in SDL2 cache output"
mkxp_verify_no_legacy_sdl2_file "$PROBE_OUT/$ANDROID_ABI" || die "legacy libSDL2.so found in probe output"
mkxp_verify_sdl2_so "$READELF" "$NM" "$SDL2_SO" || die "SDL2_mkxp artifact verification failed"
PROBE_SO="$PROBE_OUT/$ANDROID_ABI/libsdl2_probe.so"
PROBE_NEEDED="$("$READELF" -d "$PROBE_SO" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')"
printf '%s\n' "$PROBE_NEEDED" | grep -Fx 'libSDL2_mkxp.so' >/dev/null || \
    die "probe DT_NEEDED does not contain libSDL2_mkxp.so"
if printf '%s\n' "$PROBE_NEEDED" | grep -E '^(libSDL2\.so|libSDL2x\.so)$' >/dev/null; then
    die "probe DT_NEEDED contains forbidden legacy SDL2 library"
fi
mkxp_verify_load_align "$READELF" "$PROBE_SO" || die "probe LOAD alignment check failed"
log "probe DT_NEEDED: $(printf '%s\n' "$PROBE_NEEDED" | tr '\n' ' ')"
if command -v sha256sum >/dev/null 2>&1; then
    log "probe sha256: $(sha256sum "$PROBE_OUT/$ANDROID_ABI/libsdl2_probe.so")"
fi

JAVAC_BIN="${JAVAC:-javac}"
if command -v "$JAVAC_BIN" >/dev/null 2>&1; then
    if [ -z "${ANDROID_JAR:-}" ]; then
        for candidate in \
            "${ANDROID_HOME:-}/platforms/android-36/android.jar" \
            "${ANDROID_SDK_ROOT:-}/platforms/android-36/android.jar"; do
            if [ -n "$candidate" ] && [ -f "$candidate" ]; then
                ANDROID_JAR="$candidate"
                break
            fi
        done
    fi
    if [ -n "${ANDROID_JAR:-}" ] && [ -f "$ANDROID_JAR" ]; then
        JAVA_OUT="$PROBE_OUT/java"
        JAVA_SRC="$CACHE_DIR/src/SDL2-2.28.1/android-project/app/src/main/java"
        rm -rf "$JAVA_OUT"
        mkdir -p "$JAVA_OUT"
        find "$JAVA_SRC/org/libsdl/mkxp" "$PROBE_JAVA_SRC" -name '*.java' | sort > "$PROBE_BUILD/java-sources.txt"
        "$JAVAC_BIN" -source 8 -target 8 -Xlint:-options -classpath "$ANDROID_JAR" \
            -d "$JAVA_OUT" @"$PROBE_BUILD/java-sources.txt"
        log "Java compile OK: $JAVA_OUT"
    else
        log "android.jar not found; skipping Java compilation (native probe built)"
    fi
else
    log "javac not found; skipping Java compilation (native probe built)"
fi
log "done"

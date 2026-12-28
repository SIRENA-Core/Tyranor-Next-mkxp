#!/usr/bin/env bash
# Build the mkxp-z-specific SDL2 Android native library from the exact
# upstream SDL2 2.28.1 source tarball used by mkxp-z's Meson wrap.
#
# Requirements:
#   - Android NDK 30.0.16248370 (ANDROID_NDK_HOME)
#   - git or GNU patch, curl (only when downloading), sha256sum/shasum
#   - ndk-build (provided by the NDK)
#
# Environment:
#   ANDROID_NDK_HOME   NDK r30 root (defaults to $HOME/android-ndk-r30 or the SDK ndk dir)
#   MKXP_SDL2_CACHE    persistent cache/build root (defaults to <repo>/build/sdl2-cache)
#   JOBS               parallel make jobs (defaults to nproc)
#
# Output:
#   $MKXP_SDL2_CACHE/out/sdl2/arm64-v8a/libSDL2_mkxp.so
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
CACHE_DIR="${MKXP_SDL2_CACHE:-$REPO_ROOT/build/sdl2-cache}"
SDL2_VERSION="2.28.1"
SDL2_TARBALL="SDL2-${SDL2_VERSION}.tar.gz"
SDL2_URL="https://github.com/libsdl-org/SDL/releases/download/release-${SDL2_VERSION}/${SDL2_TARBALL}"
SDL2_SHA256="4977ceba5c0054dbe6c2f114641aced43ce3bf2b41ea64b6a372d6ba129cb15d"
EXPECTED_NDK_REVISION="30.0.16248370"
PATCH_FILE="$SCRIPT_DIR/patches/0001-sdl2-2.28.1-mkxp-android.patch"
ANDROID_ABI="arm64-v8a"
ANDROID_API="26"
DL_DIR="$CACHE_DIR/dl"
SRC_DIR="$CACHE_DIR/src/SDL2-${SDL2_VERSION}"
BUILD_DIR="$CACHE_DIR/build/sdl2"
OUT_DIR="$CACHE_DIR/out/sdl2"

log() { printf '[sdl2-mkxp] %s\n' "$*"; }
die() { printf '[sdl2-mkxp] ERROR: %s\n' "$*" >&2; exit 1; }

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

[ -f "$PATCH_FILE" ] || die "missing SDL2 Android patch: $PATCH_FILE"

mkdir -p "$DL_DIR" "$CACHE_DIR/src" "$BUILD_DIR" "$OUT_DIR"
TARBALL_PATH="$DL_DIR/$SDL2_TARBALL"
if [ ! -f "$TARBALL_PATH" ]; then
    command -v curl >/dev/null 2>&1 || die "SDL2 tarball missing and curl not installed"
    log "downloading $SDL2_URL"
    curl -fL --retry 3 -o "$TARBALL_PATH.part" "$SDL2_URL"
    mv "$TARBALL_PATH.part" "$TARBALL_PATH"
fi
if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL_SHA="$(sha256sum "$TARBALL_PATH" | awk '{print $1}')"
elif command -v shasum >/dev/null 2>&1; then
    ACTUAL_SHA="$(shasum -a 256 "$TARBALL_PATH" | awk '{print $1}')"
else
    die "sha256sum/shasum not available for SDL2 tarball verification"
fi
[ "$ACTUAL_SHA" = "$SDL2_SHA256" ] || \
    die "SDL2 tarball sha256 mismatch: expected ${SDL2_SHA256}, got ${ACTUAL_SHA}"
log "verified $TARBALL_PATH sha256=$ACTUAL_SHA"

rm -rf "$SRC_DIR"
mkdir -p "$SRC_DIR"
tar -xzf "$TARBALL_PATH" -C "$SRC_DIR" --strip-components=1

log "applying mkxp-z Android namespace patch"
# The standalone tarball has no meson.build (the wrapdb patch adds it). Drop
# the meson target-rename hunk when applying to the raw source tree so both
# patch files stay byte-identical for Meson/wrap builds.
APPLY_PATCH="$PATCH_FILE"
if [ ! -f "$SRC_DIR/meson.build" ] && grep -q '^--- a/meson\.build$' "$PATCH_FILE"; then
    APPLY_PATCH="$CACHE_DIR/src/.sdl2-mkxp-android-raw.patch"
    sed '/^--- a\/meson\.build$/,$d' "$PATCH_FILE" > "$APPLY_PATCH"
fi
if command -v patch >/dev/null 2>&1; then
    patch -p1 -d "$SRC_DIR" < "$APPLY_PATCH"
elif command -v git >/dev/null 2>&1; then
    (cd "$SRC_DIR" && git apply --whitespace=nowarn "$APPLY_PATCH")
else
    die "patch or git required to apply SDL2 patch"
fi
if [ "$APPLY_PATCH" != "$PATCH_FILE" ]; then
    rm -f "$APPLY_PATCH"
fi

rm -rf "$BUILD_DIR" "$OUT_DIR/$ANDROID_ABI"
mkdir -p "$BUILD_DIR/obj" "$OUT_DIR"
JOBS_VALUE="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)}"
log "ndk-build SDL2_mkxp ABI=$ANDROID_ABI API=$ANDROID_API NDK=$NDK_REVISION jobs=$JOBS_VALUE"
(
    cd "$SRC_DIR"
    "$ANDROID_NDK_HOME/ndk-build" -j"$JOBS_VALUE" \
        NDK_PROJECT_PATH=null \
        APP_BUILD_SCRIPT="$SRC_DIR/Android.mk" \
        NDK_OUT="$BUILD_DIR/obj" \
        NDK_LIBS_OUT="$OUT_DIR" \
        APP_ABI="$ANDROID_ABI" \
        APP_PLATFORM="android-${ANDROID_API}" \
        APP_MODULES="SDL2_mkxp" \
        NDK_DEBUG=0
)

SO="$OUT_DIR/$ANDROID_ABI/libSDL2_mkxp.so"
[ -f "$SO" ] || die "expected artifact missing: $SO"
log "built $SO"

READELF=""
NM=""
for host_tag in linux-x86_64 windows-x86_64 darwin-x86_64; do
    candidate_dir="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/$host_tag/bin"
    if [ -x "$candidate_dir/llvm-readelf" ] && [ -x "$candidate_dir/llvm-nm" ]; then
        READELF="$candidate_dir/llvm-readelf"
        NM="$candidate_dir/llvm-nm"
        break
    fi
done
if [ -z "$READELF" ] || [ ! -x "$READELF" ]; then
    die "llvm-readelf not found under $ANDROID_NDK_HOME/toolchains/llvm/prebuilt/*/bin; cannot verify SDL2 artifacts"
fi
if [ -z "$NM" ] || [ ! -x "$NM" ]; then
    die "llvm-nm not found under $ANDROID_NDK_HOME/toolchains/llvm/prebuilt/*/bin; cannot verify SDL2 artifacts"
fi

DYNAMIC="$("$READELF" -d "$SO")"
SONAME="$(printf '%s\n' "$DYNAMIC" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -1)"
[ "$SONAME" = "libSDL2_mkxp.so" ] || die "unexpected SONAME: '$SONAME'"
NEEDED="$(printf '%s\n' "$DYNAMIC" | sed -n 's/.*Shared library: \[\(.*\)\].*/\1/p')"
if printf '%s\n' "$NEEDED" | grep -E '^(libSDL2\.so|libSDL2x\.so)$' >/dev/null; then
    die "forbidden DT_NEEDED present: $NEEDED"
fi
log "SONAME=$SONAME"
log "DT_NEEDED: $(printf '%s\n' "$NEEDED" | tr '\n' ' ')"

LOAD_ALIGNS="$("$READELF" -lW "$SO" | awk '$1 == "LOAD" {print $NF}')"
[ -n "$LOAD_ALIGNS" ] || die "no LOAD segments found in $SO"
while IFS= read -r align; do
    [ -n "$align" ] || continue
    case "$align" in
        0x*|[0-9]*) ;;
        *) die "unparseable LOAD alignment: '$align'" ;;
    esac
    value=$((align))
    [ "$value" -ge 16384 ] || die "LOAD segment alignment $align is smaller than 16 KB"
done <<< "$LOAD_ALIGNS"
log "LOAD align: $(printf '%s\n' "$LOAD_ALIGNS" | tr '\n' ' ')"

DEFINED_SYMBOLS="$("$NM" -D --defined-only "$SO")"
SYMBOL_NAMES="$(printf '%s\n' "$DEFINED_SYMBOLS" | awk '{print $NF}')"
if printf '%s\n' "$DEFINED_SYMBOLS" | grep -E 'Java_org_libsdl_(app|app32)_' >/dev/null; then
    die "old org.libsdl.app/app32 JNI symbols found in $SO"
fi
JNI_SYMBOLS="$(printf '%s\n' "$SYMBOL_NAMES" | grep '^Java_org_libsdl_mkxp_' || true)"
[ -n "$JNI_SYMBOLS" ] || die "no org.libsdl.mkxp JNI symbols found in $SO"
JNI_COUNT="$(printf '%s\n' "$JNI_SYMBOLS" | wc -l | tr -d ' ')"
DUPLICATE_JNI="$(printf '%s\n' "$JNI_SYMBOLS" | sort | uniq -d)"
[ -z "$DUPLICATE_JNI" ] || die "duplicate exported JNI symbols: $DUPLICATE_JNI"
JNI_ONLOAD_COUNT="$(printf '%s\n' "$SYMBOL_NAMES" | grep -c '^JNI_OnLoad$' || true)"
[ "$JNI_ONLOAD_COUNT" = "1" ] || die "expected exactly one JNI_OnLoad, found $JNI_ONLOAD_COUNT"
for required in SDL_Init SDL_CreateWindow SDL_GL_SwapWindow SDL_GL_SwapWindowWithResult; do
    if ! printf '%s\n' "$SYMBOL_NAMES" | grep -Fx "$required" >/dev/null; then
        die "required exported SDL symbol missing: $required"
    fi
done
if printf '%s\n' "$SYMBOL_NAMES" | grep -Fx 'SDL_main' >/dev/null; then
    die "libSDL2_mkxp.so must not export SDL_main"
fi
log "JNI org.libsdl.mkxp symbols=$JNI_COUNT JNI_OnLoad=1"
if command -v sha256sum >/dev/null 2>&1; then
    log "sha256: $(sha256sum "$SO")"
else
    log "sha256: $(shasum -a 256 "$SO")"
fi
log "done"

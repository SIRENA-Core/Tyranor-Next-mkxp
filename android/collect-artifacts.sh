#!/usr/bin/env bash
# Collect built Android artifacts and write them plus readelf/hash evidence
# into the destination directory. Heavy tools run on local /tmp staging copies
# to avoid slow shared-filesystem metadata I/O.
# Usage (inside WSL/Linux): bash android/collect-artifacts.sh <dest-dir>
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# shellcheck source=android/sdl2/verify-artifacts.sh
source "$ROOT/android/sdl2/verify-artifacts.sh"
BUILD="${MKXP_ANDROID_BUILD_DIR:-$ROOT/build-android}"
DEST="${1:?usage: collect-artifacts.sh <dest-dir>}"
NDK="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
mkxp_find_ndk_elf_tools "$NDK" || exit 1
READELF="$MKXP_READELF"
NM="$MKXP_NM"
STRIP="$(dirname "$READELF")/llvm-strip"
if [ ! -x "$STRIP" ]; then
    echo "[collect] ERROR: llvm-strip not found next to $READELF" >&2
    exit 1
fi
STAGE="$(mktemp -d /tmp/mkxp-collect.XXXXXX)"
trap 'rm -rf "$STAGE"' EXIT

mkdir -p "$DEST/libs/arm64-v8a" "$DEST/stripped/arm64-v8a" "$DEST/evidence"

MKXP_SO="$BUILD/android/libmkxp-z.so"
if [[ ! -f "$MKXP_SO" ]]; then
    MKXP_SO="$BUILD/libmkxp-z.so"
fi
if [[ ! -f "$MKXP_SO" ]]; then
    echo "[collect] ERROR: missing libmkxp-z.so under $BUILD" >&2
    exit 1
fi
SDL_SO="${MKXP_SDL2_SO:-$BUILD/subprojects/SDL2-2.28.1/libSDL2_mkxp.so}"
if [[ ! -f "$SDL_SO" && -f "$ROOT/build/sdl2-standalone/libSDL2_mkxp.so" ]]; then
    SDL_SO="$ROOT/build/sdl2-standalone/libSDL2_mkxp.so"
fi
if [[ ! -f "$SDL_SO" ]]; then
    echo "[collect] ERROR: missing libSDL2_mkxp.so (set MKXP_SDL2_SO)" >&2
    exit 1
fi
LIBCXX_SO="$NDK/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"

cp "$MKXP_SO" "$STAGE/libmkxp-z.so"
cp "$SDL_SO" "$STAGE/libSDL2_mkxp.so"
# Fail closed before writing any artifact into DEST.
mkxp_verify_no_legacy_sdl2_file "$DEST/libs/arm64-v8a" || exit 1
mkxp_verify_no_legacy_sdl2_file "$DEST/stripped/arm64-v8a" || exit 1
mkxp_verify_no_legacy_sdl2_file "$(dirname "$MKXP_SO")" || exit 1
mkxp_verify_no_legacy_sdl2_file "$(dirname "$SDL_SO")" || exit 1
mkxp_verify_sdl2_so "$READELF" "$NM" "$STAGE/libSDL2_mkxp.so" || exit 1
mkxp_verify_mkxp_so "$READELF" "$NM" "$STAGE/libmkxp-z.so" || exit 1
if [[ -f "$LIBCXX_SO" ]]; then
    cp "$LIBCXX_SO" "$STAGE/libc++_shared.so"
fi

: > "$STAGE/summary.txt"
for name in mkxp-z SDL2_mkxp; do
    src="$STAGE/lib${name}.so"
    cp "$src" "$STAGE/lib${name}.stripped.so"
    "$STRIP" --strip-unneeded "$STAGE/lib${name}.stripped.so"
    "$READELF" -h -lW -d -Ws "$src" > "$STAGE/readelf-${name}.txt"
    "$NM" -D --defined-only "$src" > "$STAGE/symbols-${name}.txt"
    {
        echo "== lib${name}.so =="
        echo "unstripped_size=$(stat -c %s "$src")"
        echo "stripped_size=$(stat -c %s "$STAGE/lib${name}.stripped.so")"
        echo "soname=$("$READELF" -d "$src" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p')"
        echo "needed=$("$READELF" -d "$src" | sed -n 's/.*NEEDED.*\[\(.*\)\].*/\1/p' | tr '\n' ' ')"
        echo "load_align=$("$READELF" -lW "$src" | awk '$1=="LOAD" {print $NF}' | tr '\n' ' ')"
        echo "runpath=$("$READELF" -d "$src" | sed -n 's/.*RUNPATH.*\[\(.*\)\].*/\1/p')"
    } >> "$STAGE/summary.txt"
done

if [[ -f "$STAGE/libc++_shared.so" ]]; then
    {
        echo "== libc++_shared.so (NDK runtime) =="
        echo "size=$(stat -c %s "$STAGE/libc++_shared.so")"
    } >> "$STAGE/summary.txt"
fi

(cd "$STAGE" && sha256sum libmkxp-z.so libSDL2_mkxp.so libmkxp-z.stripped.so libSDL2_mkxp.stripped.so libc++_shared.so 2>/dev/null || true) > "$STAGE/SHA256SUMS"

# Never leave an old release identity alongside partially refreshed libraries.
rm -f "$DEST/manifest.json"
manifest_args=()
cp "$STAGE/libmkxp-z.so" "$DEST/libs/arm64-v8a/libmkxp-z.so"
cp "$STAGE/libSDL2_mkxp.so" "$DEST/libs/arm64-v8a/libSDL2_mkxp.so"
cp "$STAGE/libmkxp-z.stripped.so" "$DEST/stripped/arm64-v8a/libmkxp-z.so"
cp "$STAGE/libSDL2_mkxp.stripped.so" "$DEST/stripped/arm64-v8a/libSDL2_mkxp.so"
if [[ -f "$STAGE/libc++_shared.so" ]]; then
    cp "$STAGE/libc++_shared.so" "$DEST/libs/arm64-v8a/libc++_shared.so"
    manifest_args+=(--with-libcxx)
fi
cp "$STAGE/summary.txt" "$DEST/evidence/summary.txt"
cp "$STAGE/readelf-mkxp-z.txt" "$DEST/evidence/readelf-mkxp-z.txt"
cp "$STAGE/readelf-SDL2_mkxp.txt" "$DEST/evidence/readelf-SDL2_mkxp.txt"
cp "$STAGE/symbols-mkxp-z.txt" "$DEST/evidence/symbols-mkxp-z.txt"
cp "$STAGE/symbols-SDL2_mkxp.txt" "$DEST/evidence/symbols-SDL2_mkxp.txt"
cp "$STAGE/SHA256SUMS" "$DEST/SHA256SUMS"
python3 "$ROOT/android/write-artifact-manifest.py" "$DEST" "${manifest_args[@]}"

cat "$DEST/SHA256SUMS"
echo "---"
cat "$DEST/evidence/summary.txt"

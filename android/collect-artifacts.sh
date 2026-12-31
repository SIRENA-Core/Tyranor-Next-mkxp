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
OUT_STAGE="$(mktemp -d "${TMPDIR:-/tmp}/mkxp-collect-out.XXXXXX")"
trap 'rm -rf "$STAGE" "$OUT_STAGE"' EXIT

mkdir -p "$OUT_STAGE/libs/arm64-v8a" "$OUT_STAGE/stripped/arm64-v8a" "$OUT_STAGE/evidence"

MKXP_SO="$BUILD/android/libmkxp-z.so"
if [[ ! -f "$MKXP_SO" ]]; then
    MKXP_SO="$BUILD/libmkxp-z.so"
fi
if [[ ! -f "$MKXP_SO" ]]; then
    echo "[collect] ERROR: missing libmkxp-z.so under $BUILD" >&2
    exit 1
fi
if [[ -n "${MKXP_SDL2_SO:-}" ]]; then
    SDL_SO="$MKXP_SDL2_SO"
else
    SDL_SO="$BUILD/subprojects/SDL2-2.28.1/libSDL2_mkxp.so"
fi
if [[ ! -f "$SDL_SO" ]]; then
    echo "[collect] ERROR: missing libSDL2_mkxp.so (set MKXP_SDL2_SO)" >&2
    exit 1
fi
HOST_SYSTEM="$(uname -s)"
HOST_ARCH="$(uname -m)"
case "$HOST_SYSTEM" in
    Linux*) HOST_TAG="linux-x86_64" ;;
    Darwin*) HOST_TAG="darwin-x86_64" ;;
    MINGW*|MSYS*|CYGWIN*) HOST_TAG="windows-x86_64" ;;
    *) HOST_TAG="linux-x86_64" ;;
esac
LIBCXX_SO="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
if [[ ! -f "$LIBCXX_SO" ]]; then
    echo "[collect] ERROR: missing libc++_shared.so under $NDK (host tag $HOST_TAG)" >&2
    exit 1
fi

cp "$MKXP_SO" "$STAGE/libmkxp-z.so"
cp "$SDL_SO" "$STAGE/libSDL2_mkxp.so"
cp "$LIBCXX_SO" "$STAGE/libc++_shared.so"
# Fail closed before writing any artifact into DEST.
mkxp_verify_no_legacy_sdl2_file "$DEST/libs/arm64-v8a" || exit 1
mkxp_verify_no_legacy_sdl2_file "$DEST/stripped/arm64-v8a" || exit 1
mkxp_verify_no_legacy_sdl2_file "$(dirname "$MKXP_SO")" || exit 1
mkxp_verify_no_legacy_sdl2_file "$(dirname "$SDL_SO")" || exit 1
mkxp_verify_sdl2_so "$READELF" "$NM" "$STAGE/libSDL2_mkxp.so" || exit 1
mkxp_verify_mkxp_so "$READELF" "$NM" "$STAGE/libmkxp-z.so" || exit 1
mkxp_verify_libcxx_so "$READELF" "$NM" "$STAGE/libc++_shared.so" || exit 1

: > "$STAGE/summary.txt"
for name in mkxp-z SDL2_mkxp; do
    src="$STAGE/lib${name}.so"
    cp "$src" "$STAGE/lib${name}.stripped.so"
    "$STRIP" --strip-unneeded "$STAGE/lib${name}.stripped.so"
    if [ "$name" = "mkxp-z" ]; then
        mkxp_verify_mkxp_so "$READELF" "$NM" "$STAGE/lib${name}.stripped.so" || exit 1
    else
        mkxp_verify_sdl2_so "$READELF" "$NM" "$STAGE/lib${name}.stripped.so" || exit 1
    fi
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

{
    echo "== libc++_shared.so (NDK runtime) =="
    echo "size=$(stat -c %s "$STAGE/libc++_shared.so")"
    echo "sha256=$(sha256sum "$STAGE/libc++_shared.so" | awk '{print $1}')"
    echo "soname=$("$READELF" -d "$STAGE/libc++_shared.so" | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p')"
} >> "$STAGE/summary.txt"

(cd "$STAGE" && sha256sum libmkxp-z.so libSDL2_mkxp.so libmkxp-z.stripped.so libSDL2_mkxp.stripped.so libc++_shared.so) > "$STAGE/SHA256SUMS"

# Populate a fresh staging tree, generate manifest/SHA there, then swap into DEST
# so an interrupted run never leaves mixed old/new libraries or stale manifest.
manifest_args=(--with-libcxx)
cp "$STAGE/libmkxp-z.so" "$OUT_STAGE/libs/arm64-v8a/libmkxp-z.so"
cp "$STAGE/libSDL2_mkxp.so" "$OUT_STAGE/libs/arm64-v8a/libSDL2_mkxp.so"
cp "$STAGE/libmkxp-z.stripped.so" "$OUT_STAGE/stripped/arm64-v8a/libmkxp-z.so"
cp "$STAGE/libSDL2_mkxp.stripped.so" "$OUT_STAGE/stripped/arm64-v8a/libSDL2_mkxp.so"
cp "$STAGE/libc++_shared.so" "$OUT_STAGE/libs/arm64-v8a/libc++_shared.so"
cp "$STAGE/summary.txt" "$OUT_STAGE/evidence/summary.txt"
cp "$STAGE/readelf-mkxp-z.txt" "$OUT_STAGE/evidence/readelf-mkxp-z.txt"
cp "$STAGE/readelf-SDL2_mkxp.txt" "$OUT_STAGE/evidence/readelf-SDL2_mkxp.txt"
cp "$STAGE/symbols-mkxp-z.txt" "$OUT_STAGE/evidence/symbols-mkxp-z.txt"
cp "$STAGE/symbols-SDL2_mkxp.txt" "$OUT_STAGE/evidence/symbols-SDL2_mkxp.txt"
cp "$STAGE/SHA256SUMS" "$OUT_STAGE/SHA256SUMS"
python3 "$ROOT/android/write-artifact-manifest.py" "$OUT_STAGE" "${manifest_args[@]}"
rm -rf "$DEST"
mkdir -p "$(dirname "$DEST")"
mv "$OUT_STAGE" "$DEST"
OUT_STAGE=""
trap 'rm -rf "$STAGE" ${OUT_STAGE:+"$OUT_STAGE"}' EXIT

cat "$DEST/SHA256SUMS"
echo "---"
cat "$DEST/evidence/summary.txt"

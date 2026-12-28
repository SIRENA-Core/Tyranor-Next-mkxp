#!/usr/bin/env bash
# Copy the working tree to a WSL ext4 build tree.
# Run from WSL: bash <repo>/android/sync-source-to-wsl.sh [--clean]
set -euo pipefail

SRC="$(cd "$(dirname "$0")/.." && pwd)"
DST="${MKXP_WSL_SRC:-$HOME/mkxp-wsl-src}"

if [[ "${1:-}" == "--clean" ]]; then
    rm -rf "$DST"
fi

mkdir -p "$DST/subprojects"

cd "$SRC"
cp -a assets binding keyrings linux macos scripts shader src tests windows \
    COPYING README.md distscript.py freebsd-checksum.py freebsd-mirror-selector.py \
    git-hash meson.build meson_options.txt mkxp.json screenshot.png "$DST"/
mkdir -p "$DST/android"
tar -C android --exclude=out --exclude=probe/build -cf - . | tar -C "$DST/android" -xf -

if [[ "${1:-}" == "--clean" || "${1:-}" == "--deps" ]]; then
    cp -a subprojects/packagefiles subprojects/common subprojects/packagecache "$DST/subprojects"/
    cp -a subprojects/*.wrap "$DST/subprojects"/
fi

echo "Synced $SRC -> $DST"

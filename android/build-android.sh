#!/usr/bin/env bash
# Build mkxp-z for Android (arm64-v8a, API 26) on Linux/WSL.
# Usage: android/build-android.sh [setup|compile|all]
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR="${MKXP_ANDROID_BUILD_DIR:-$ROOT/build-android}"
NDK_ROOT="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
LOCAL_PREFIX="${MKXP_LOCAL_PREFIX:-$HOME/local}"
NDK_BIN="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin"

if [[ ! -x "$NDK_BIN/aarch64-linux-android26-clang" ]]; then
    echo "Android NDK 30.0.16248370 not found at $NDK_ROOT" >&2
    exit 1
fi

export PATH="$ROOT/android/toolchain:$NDK_BIN:$LOCAL_PREFIX/usr/bin:$PATH"
export LD_LIBRARY_PATH="$LOCAL_PREFIX/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PYTHONPATH="$LOCAL_PREFIX/usr/lib/python3/dist-packages${PYTHONPATH:+:$PYTHONPATH}"
# Host baseruby (user-space .deb extracted under LOCAL_PREFIX) needs its
# stdlib and architecture extension directories on RUBYLIB.
HOST_RUBYLIB="${MKXP_HOST_RUBYLIB:-$LOCAL_PREFIX/usr/lib/ruby/3.3.0:$LOCAL_PREFIX/usr/lib/x86_64-linux-gnu/ruby/3.3.0}"
export RUBYLIB="$HOST_RUBYLIB${RUBYLIB:+:$RUBYLIB}"
if [[ -d "$LOCAL_PREFIX/usr/share/bison" ]]; then
    export BISON_PKGDATADIR="$LOCAL_PREFIX/usr/share/bison"
fi
# Ruby's extension sub-makes inherit LD from the environment; its top-level
# Makefile sets LD=false for static Ruby, so point sub-makes at the NDK driver.
export LD="aarch64-linux-android26-clang -shared"
export ANDROID_NDK_HOME="$NDK_ROOT"
export ANDROID_NDK_ROOT="$NDK_ROOT"
export ANDROID_NDK="$NDK_ROOT"

MODE="${1:-all}"
if [[ "$MODE" == "setup" || "$MODE" == "all" ]]; then
    meson setup "$BUILD_DIR" "$ROOT" \
        --cross-file "$ROOT/android/cross/aarch64-linux-android26.ini" \
        --buildtype=release \
        -Ddefault_system=disabled \
        -Dopenssl=disabled \
        -Dangle=disabled \
        -Dextra_shaders=disabled \
        -Duse_miniffi=false \
        -Dcjk_fallback_font=true \
        -Dworkdir_current=true \
        -Dalsa=disabled -Djack=disabled -Doss=disabled \
        -Dpipewire=disabled -Dpulseaudio=disabled \
        --wipe
elif [[ "$MODE" == "reconfigure" ]]; then
    meson setup "$BUILD_DIR" --reconfigure
fi
if [[ "$MODE" == "compile" || "$MODE" == "all" ]]; then
    meson compile -C "$BUILD_DIR"
fi

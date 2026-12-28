#!/usr/bin/env bash
# Standalone SDL2 Android shared library build (same options as mkxp-z's
# vendored SDL2 subproject, with use_hidapi=auto for the official Android
# Java backend). Used to refresh libSDL2_mkxp.so without reconfiguring all
# of mkxp-z. The source tree must include the mkxp Android namespace patch.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
# shellcheck source=android/sdl2/verify-artifacts.sh
source "$ROOT/android/sdl2/verify-artifacts.sh"

SRC_ROOT="${MKXP_SRC_ROOT:-$ROOT}"
BUILD="${MKXP_SDL2_BUILD:-$ROOT/build/sdl2-standalone}"
NDK_ROOT="${ANDROID_NDK_HOME:-$HOME/android-ndk-r30}"
LOCAL_PREFIX="${MKXP_LOCAL_PREFIX:-$HOME/local}"
NDK_BIN="$NDK_ROOT/toolchains/llvm/prebuilt/linux-x86_64/bin"

export PATH="$SRC_ROOT/android/toolchain:$NDK_BIN:$LOCAL_PREFIX/usr/bin:$PATH"
export LD_LIBRARY_PATH="$LOCAL_PREFIX/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export PYTHONPATH="$LOCAL_PREFIX/usr/lib/python3/dist-packages${PYTHONPATH:+:$PYTHONPATH}"
export ANDROID_NDK_HOME="$NDK_ROOT"
export ANDROID_NDK_ROOT="$NDK_ROOT"
export ANDROID_NDK="$NDK_ROOT"

if [[ ! -f "$BUILD/build.ninja" ]]; then
    meson setup "$BUILD" "$SRC_ROOT/subprojects/SDL2-2.28.1" \
        --cross-file "$SRC_ROOT/android/cross/aarch64-linux-android26.ini" \
        --buildtype=release \
        -Ddefault_library=shared \
        -Dtest=false -Drun_test=false \
        -Duse_atomic=enabled -Duse_audio=disabled -Duse_cpuinfo=enabled \
        -Duse_events=enabled -Duse_file=enabled -Duse_filesystem=enabled \
        -Duse_joystick=enabled -Duse_haptic=disabled -Duse_hidapi=auto \
        -Duse_loadso=enabled -Duse_locale=disabled -Duse_render=enabled \
        -Duse_power=enabled -Duse_sensor=disabled -Duse_threads=enabled \
        -Duse_timers=enabled -Duse_video=enabled \
        -Duse_video_kmsdrm=disabled -Duse_video_x11=disabled \
        -Duse_video_wayland=disabled -Duse_video_wayland_libdecor=disabled \
        -Duse_video_opengl=disabled -Duse_video_openglesv2=enabled \
        -Duse_video_vulkan=disabled -Duse_video_offscreen=disabled \
        -Dprefer_dlopen=false -Dsystem_iconv=disabled -Dangle=disabled
fi
meson compile -C "$BUILD"

SO="$BUILD/libSDL2_mkxp.so"
[ -f "$SO" ] || { echo "[sdl2-standalone] ERROR: missing $SO" >&2; exit 1; }
mkxp_verify_no_legacy_sdl2_file "$BUILD" || exit 1
mkxp_find_ndk_elf_tools "$NDK_ROOT" || exit 1
mkxp_verify_sdl2_so "$MKXP_READELF" "$MKXP_NM" "$SO" || exit 1
ls -la "$SO"

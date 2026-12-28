#!/usr/bin/env bash
# Host-side and NDK compile-only checks for the mkxp-z Android host prototype.
# Run in WSL/Linux (needs g++). NDK check runs when aarch64-linux-android26-clang++
# is found (set NDK_BIN to its bin directory to override).
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"
CXX="${CXX:-g++}"
TMP="${TMPDIR:-/tmp}/mkxp-host-checks"
mkdir -p "$TMP"
# NDK clang may be a Windows executable under WSL; use a repo-relative output
# directory visible to both WSL and Windows.
NDK_OUT="build/host-checks"
mkdir -p "$NDK_OUT"

echo "[1/3] host contract + managed config + hooks tests"
"$CXX" -std=c++14 -pthread -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough \
    -I src -I android/platform \
    android/platform/mkxp_host_contract.cpp \
    android/platform/mkxp_managed_config.cpp \
    android/platform/mkxp_utf8.cpp \
    src/host_hooks.cpp \
    android/tests/mkxp_host_contract_test.cpp \
    -o "$TMP/mkxp_host_contract_test"
"$TMP/mkxp_host_contract_test"

"$CXX" -std=c++14 -pthread -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough \
    -Wno-missing-field-initializers -Wno-deprecated-copy -Wno-reorder \
    -DMKXPZ_ALCDEVICE=ALCdevice \
    -ffunction-sections -fdata-sections \
    -I android/tests/stub_sdl -I src -I src/etc -I src/display -I src/display/gl \
    -I src/filesystem -I src/input -I src/util -I src/util/sigslot \
    -I src/util/sigslot/adapter -I src/audio -I android/platform -I android/tests \
    src/eventthread.cpp \
    src/host_hooks.cpp \
    android/tests/host_sdl_stub.cpp \
    android/tests/eventthread_test_support.cpp \
    android/tests/mkxp_pause_state_test.cpp \
    -Wl,--gc-sections \
    -o "$TMP/mkxp_pause_state_test"
"$TMP/mkxp_pause_state_test"

echo "[1b/3] keybindings path test (stub SDL headers)"
"$CXX" -std=c++14 -Wall -Wextra -Wno-unused-parameter \
    -I src -I src/input -I src/util -I android/tests/stub_sdl \
    android/tests/keybindings_path_test.cpp src/input/keybindings.cpp \
    -o "$TMP/keybindings_path_test"
"$TMP/keybindings_path_test"

"$CXX" -std=c++14 -pthread -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough \
    -I android/tests/stub_jni -I src -I android/platform \
    android/tests/mkxp_jni_callback_test.cpp \
    android/platform/mkxp_host_contract.cpp \
    android/platform/mkxp_engine_bridge.cpp \
    android/platform/mkxp_managed_config.cpp \
    android/platform/mkxp_utf8.cpp \
    -o "$TMP/mkxp_jni_callback_test"
"$TMP/mkxp_jni_callback_test"

echo "[1c/3] write overlay core + UTF-16 INI + Ruby overlay adapter tests"
"$CXX" -std=gnu++14 -O1 -Wall -Wextra -Wno-unused-parameter -DMKXPZ_ANDROID_OVERLAY \
    android/platform/overlay.cpp android/tests/overlay_test.cpp \
    -o "$TMP/overlay_test"
"$TMP/overlay_test" | tail -1
"$CXX" -std=c++14 -O1 -Wall -Wextra -Wno-unused-parameter \
    -I src android/tests/iniconfig_utf16_test.cpp src/util/iniconfig.cpp \
    -o "$TMP/iniconfig_utf16_test"
"$TMP/iniconfig_utf16_test"
if command -v ruby >/dev/null 2>&1; then
    ruby android/tests/overlay_binding_mock_test.rb | tail -1
else
    echo "ruby not found; skipped overlay_binding_mock_test.rb"
fi

echo "[2/3] host engine bridge tests (fake engine entry)"
"$CXX" -std=c++14 -pthread -Wall -Wextra \
    -I src -I android/platform \
    android/platform/mkxp_host_contract.cpp \
    android/platform/mkxp_engine_bridge.cpp \
    android/platform/mkxp_utf8.cpp \
    android/tests/mkxp_engine_bridge_test.cpp \
    -o "$TMP/mkxp_engine_bridge_test"
"$TMP/mkxp_engine_bridge_test"

NDK_BIN="${NDK_BIN:-}"
if [ -z "$NDK_BIN" ]; then
    for candidate in \
        "${ANDROID_NDK_HOME:-}/toolchains/llvm/prebuilt"/*/bin \
        "${ANDROID_HOME:-}/ndk/30.0.16248370/toolchains/llvm/prebuilt"/*/bin \
        "$HOME/Android/Sdk/ndk/30.0.16248370/toolchains/llvm/prebuilt"/*/bin; do
        if [ -x "$candidate/aarch64-linux-android26-clang++" ]; then
            NDK_BIN="$candidate"
            break
        fi
    done
fi

if [ -n "$NDK_BIN" ] && [ -x "$NDK_BIN/aarch64-linux-android26-clang++" ]; then
    CXXNDK="$NDK_BIN/aarch64-linux-android26-clang++"
    echo "[3/3] NDK arm64-v8a API 26 compile-only"
    "$CXXNDK" -std=c++14 -Wall -Wextra -Wno-unused-parameter -Wno-implicit-fallthrough \
        -I src -I android/platform -c android/platform/mkxp_host_contract.cpp \
        -o "$NDK_OUT/mkxp_host_contract.o"
    "$CXXNDK" -std=c++14 -I src -I android/platform -c android/platform/mkxp_managed_config.cpp \
        -o "$NDK_OUT/mkxp_managed_config.o"
    "$CXXNDK" -std=c++14 -I src -I android/platform -c android/platform/mkxp_utf8.cpp \
        -o "$NDK_OUT/mkxp_utf8.o"
    "$CXXNDK" -std=c++14 -I src -c src/host_hooks.cpp -o "$NDK_OUT/host_hooks.o"
    "$CXXNDK" -std=c++14 -Wall -Wextra -I src -I android/platform \
        -c android/platform/mkxp_engine_bridge.cpp -o "$NDK_OUT/mkxp_engine_bridge.o"
    "$CXXNDK" -std=c++14 -Wall -Wextra -I src -I android/platform \
        -c android/platform/mkxp_jni.cpp -o "$NDK_OUT/mkxp_jni.o"
    "$CXXNDK" -std=c++14 -Wall -Wextra \
        -c android/platform/mkxp_android.cpp -o "$NDK_OUT/mkxp_android.o"
    echo "NDK compile-only: OK (arm64-v8a API 26 objects in $NDK_OUT)"

    echo "[extra] mkxp_engine_entry.cpp syntax-only against compile-only SDL stubs (NOT a real M0 build)"
    "$CXXNDK" -std=c++14 -fsyntax-only \
        -DMKXPZ_INIT_GL_LATER -DMKXPZ_VERSION='"2.4.2"' -DMKXPZ_ALCDEVICE=ALCdevice \
        -I android/tests/stub_sdl -I src -I src/etc -I src/display -I src/display/gl \
        -I src/filesystem -I src/input -I src/util -I src/util/sigslot \
        -I src/util/sigslot/adapter -I android/platform \
        android/platform/mkxp_engine_entry.cpp
    echo "engine entry syntax-only: OK"

    echo "[extra] eventthread.cpp syntax-only against stub SDL/AL headers"
    "$CXXNDK" -std=c++14 -fsyntax-only -DMKXPZ_ALCDEVICE=ALCdevice \
        -Wno-reorder -Wno-deprecated-copy -Wno-missing-field-initializers \
        -I android/tests/stub_sdl -I src -I src/etc -I src/display -I src/display/gl \
        -I src/filesystem -I src/input -I src/util -I src/util/sigslot \
        -I src/util/sigslot/adapter -I src/audio -I android/platform -I android/tests \
        src/eventthread.cpp
    echo "eventthread syntax-only: OK"
else
    echo "NDK clang++ not found; skipped arm64 compile-only check (set NDK_BIN)"
fi

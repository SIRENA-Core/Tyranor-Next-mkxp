#!/usr/bin/env bash
set -euo pipefail

ndk=30.0.16248370
platform=android-37.2
sdk="${ANDROID_HOME:?Android SDK required}"
for attempt in 1 2 3; do
    if "$sdk/cmdline-tools/latest/bin/sdkmanager" --sdk_root="$sdk" --channel=0 \
            --install "ndk;$ndk" "platforms;$platform"; then
        break
    fi
    if [[ $attempt == 3 ]]; then exit 1; fi
    sleep 10
done
bin="$sdk/ndk/$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
test -x "$bin/aarch64-linux-android26-clang++"
test -s "$sdk/platforms/$platform/android.jar"
{
    echo "ANDROID_NDK_HOME=$sdk/ndk/$ndk"
    echo "NDK_BIN=$bin"
    echo "ANDROID_JAR=$sdk/platforms/$platform/android.jar"
} >> "$GITHUB_ENV"

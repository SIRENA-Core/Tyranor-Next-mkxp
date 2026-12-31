#!/usr/bin/env bash
# JVM checks for the pure Java host logic and compile-only check of the
# Android host Activity against temporary main-repo stubs + android.jar.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
cd "$ROOT"
JAVAC="${JAVAC:-javac}"
JAVA="${JAVA:-java}"
# Windows JDK (Git Bash / MSYS) expects ';' between classpath entries.
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*)
        CP_SEP=';'
        # Windows javac/java do not understand MSYS '/tmp' paths; convert the
        # classpath directories to native paths before joining them.
        to_native() { cygpath -m "$1" 2>/dev/null || printf '%s' "$1"; }
        ;;
    *)
        CP_SEP=':'
        to_native() { printf '%s' "$1"; }
        ;;
esac
TMP="${TMPDIR:-/tmp}/mkxp-java-checks"
rm -rf "$TMP"
mkdir -p "$TMP/logic" "$TMP/stub"

echo "[1/2] pure Java gate/launch/lifecycle/timeout/input logic tests"
"$JAVAC" --release 17 -d "$TMP/logic" \
    android/host/java/com/core/mkxp/MkxpErrorCode.java \
    android/host/java/com/core/mkxp/MkxpUtf8.java \
    android/host/java/com/core/mkxp/MkxpLaunchExtras.java \
    android/host/java/com/core/mkxp/MkxpSessionGate.java \
    android/host/java/com/core/mkxp/MkxpSurfaceState.java \
    android/host/java/com/core/mkxp/MkxpExitReason.java \
    android/host/java/com/core/mkxp/MkxpHostPolicy.java \
    android/host/java/com/core/mkxp/MkxpBackKeyPolicy.java \
    android/host/java/com/core/mkxp/MkxpShutdownState.java \
    android/host/java/com/core/mkxp/MkxpLaunchSpec.java \
    android/host/java/com/core/mkxp/MkxpMessageBox.java \
    android/host/java/com/core/mkxp/MkxpInputSink.java \
    android/host/java/com/core/mkxp/NativeMkxp.java \
    android/host/tests/pure_stubs/android/view/KeyEvent.java \
    android/host/tests/pure_stubs/android/view/InputDevice.java \
    android/host/tests/pure_stubs/android/view/Surface.java \
    android/host/tests/compile_stubs/com/core/input/CanonicalKeys.java \
    android/host/tests/compile_stubs/com/core/input/InputSink.java \
    android/host/tests/com/core/mkxp/MkxpHostLogicTest.java \
    android/host/tests/com/core/mkxp/MkxpMessageBoxTest.java \
    android/host/tests/com/core/mkxp/MkxpInputSinkTest.java \
    android/host/tests/com/core/mkxp/MkxpBackKeyPolicyTest.java
"$JAVA" -cp "$TMP/logic" com.core.mkxp.MkxpHostLogicTest
"$JAVA" -cp "$TMP/logic" com.core.mkxp.MkxpMessageBoxTest
"$JAVA" -cp "$TMP/logic" com.core.mkxp.MkxpInputSinkTest
"$JAVA" -cp "$TMP/logic" com.core.mkxp.MkxpBackKeyPolicyTest

ANDROID_JAR="${ANDROID_JAR:-}"
if [ -z "$ANDROID_JAR" ]; then
    for base in \
        "${ANDROID_HOME:-}" \
        "${ANDROID_SDK_ROOT:-}" \
        "$HOME/Android/Sdk" \
        "$HOME/AppData/Local/Android/Sdk"; do
        for api in android-37.2 android-36 android-37.0; do
            if [ -n "$base" ] && [ -f "$base/platforms/$api/android.jar" ]; then
                ANDROID_JAR="$(to_native "$base/platforms/$api/android.jar")"
                break
            fi
        done
        [ -n "$ANDROID_JAR" ] && break
    done
fi

if [ -n "$ANDROID_JAR" ] && [ -f "$ANDROID_JAR" ]; then
    echo "[2/2] Activity compile-only check against main-repo stubs"
    STUB_DIR="$(to_native "$TMP/stub")"
    "$JAVAC" --release 17 -cp "$ANDROID_JAR" -d "$STUB_DIR" \
        $(find android/host/tests/compile_stubs -name '*.java') \
        android/host/java/com/core/mkxp/*.java
    STUB_CP="$(to_native "$TMP/stub")"
    "$JAVAC" --release 17 -cp "$STUB_CP$CP_SEP$ANDROID_JAR" -d "$STUB_DIR" \
        android/host/tests/com/core/mkxp/MkxpInputSinkTest.java
    "$JAVA" -cp "$STUB_CP$CP_SEP$ANDROID_JAR" com.core.mkxp.MkxpInputSinkTest
    echo "Java compile-only check: OK"
else
    echo "android.jar not found; skipped Activity stub compile (set ANDROID_JAR)"
fi

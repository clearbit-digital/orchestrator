#!/usr/bin/env bash
#
# Build the Android app in release mode, sign the APK and run it on the connected device.
#
#   mobile/build-android.sh
#
# The desktop build must exist first (the app compiles the proxies in build/remote_gen):
#   cmake --preset release && cmake --build build
#
# Everything can be overridden from the environment, e.g.:
#   QT_ANDROID_DIR=~/Qt/6.11.2/android_arm64_v8a \
#   ANDROID_SDK_ROOT=~/Android/Sdk \
#   ORCH_ANDROID_KEYSTORE=~/.android/orchestrator-release.jks \
#   ORCH_ANDROID_KEY_ALIAS=orchestrator \
#   mobile/build-android.sh
#
# Set SKIP_INSTALL=1 to only build and sign, or SKIP_LAUNCH=1 to install without launching.

set -euo pipefail

REPO_ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
BUILD_DIR=${BUILD_DIR:-$REPO_ROOT/build-android}

QT_ANDROID_DIR=${QT_ANDROID_DIR:-$HOME/Qt/6.11.2/android_arm64_v8a}
QT_HOST_PATH=${QT_HOST_PATH:-/usr}
ORCH_REMOTE_GEN_DIR=${ORCH_REMOTE_GEN_DIR:-$REPO_ROOT/build/remote_gen}

# Prefer an explicitly requested SDK, then an SDK that actually ships an NDK (some setups export
# ANDROID_SDK_ROOT at a bare SDK without one), then the conventional locations.
has_ndk() { [ -n "${1:-}" ] && ls -d "$1"/ndk/* >/dev/null 2>&1; }
if [ -n "${ORCH_ANDROID_SDK:-}" ]; then
    ANDROID_SDK_ROOT=$ORCH_ANDROID_SDK
elif has_ndk "${ANDROID_SDK_ROOT:-}"; then
    ANDROID_SDK_ROOT=$ANDROID_SDK_ROOT
elif has_ndk "$HOME/Android/Sdk"; then
    ANDROID_SDK_ROOT=$HOME/Android/Sdk
else
    ANDROID_SDK_ROOT=${ANDROID_SDK_ROOT:-$HOME/Android/Sdk}
fi

# Signing: a release keystore and its password. The password lives in a sibling .pass file
# unless ORCH_ANDROID_KEYSTORE_PASS is set directly.
KEYSTORE=${ORCH_ANDROID_KEYSTORE:-$HOME/.android/orchestrator-release.jks}
KEYSTORE_PASS_FILE=${ORCH_ANDROID_KEYSTORE_PASS_FILE:-${KEYSTORE%.jks}.pass}
KEY_ALIAS=${ORCH_ANDROID_KEY_ALIAS:-orchestrator}

PACKAGE=${ORCH_ANDROID_PACKAGE:-dev.orchestrator.mobile}
ACTIVITY=${ORCH_ANDROID_ACTIVITY:-org.qtproject.qt.android.bindings.QtActivity}

log() { printf '\n==> %s\n' "$*"; }

# --- locate tools -------------------------------------------------------------------------

if [ ! -x "$QT_ANDROID_DIR/bin/qt-cmake" ]; then
    echo "error: qt-cmake not found at $QT_ANDROID_DIR/bin/qt-cmake" >&2
    echo "       set QT_ANDROID_DIR to your Qt for Android (arm64-v8a) installation" >&2
    exit 1
fi

ANDROID_NDK_ROOT=${ANDROID_NDK_ROOT:-$(ls -d "$ANDROID_SDK_ROOT"/ndk/* 2>/dev/null | sort -V | tail -1 || true)}
if [ -z "${ANDROID_NDK_ROOT:-}" ]; then
    echo "error: no NDK found under $ANDROID_SDK_ROOT/ndk" >&2
    exit 1
fi

ADB=${ADB:-$(command -v adb || echo "$ANDROID_SDK_ROOT/platform-tools/adb")}
BUILD_TOOLS=$(ls -d "$ANDROID_SDK_ROOT"/build-tools/* 2>/dev/null | sort -V | tail -1 || true)
if [ -z "$BUILD_TOOLS" ]; then
    echo "error: no build-tools found under $ANDROID_SDK_ROOT/build-tools" >&2
    exit 1
fi
ZIPALIGN="$BUILD_TOOLS/zipalign"
APKSIGNER="$BUILD_TOOLS/apksigner"

# --- configure (release) ------------------------------------------------------------------

if [ ! -f "$ORCH_REMOTE_GEN_DIR/RemoteTypes.h" ]; then
    echo "error: $ORCH_REMOTE_GEN_DIR/RemoteTypes.h is missing. Build the desktop app first:" >&2
    echo "       cmake --preset release && cmake --build $REPO_ROOT/build" >&2
    exit 1
fi

log "Configuring release build in $BUILD_DIR"
"$QT_ANDROID_DIR/bin/qt-cmake" -S "$REPO_ROOT/mobile" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DQT_HOST_PATH="$QT_HOST_PATH" \
    -DANDROID_SDK_ROOT="$ANDROID_SDK_ROOT" \
    -DANDROID_NDK_ROOT="$ANDROID_NDK_ROOT" \
    -DORCH_REMOTE_GEN_DIR="$ORCH_REMOTE_GEN_DIR"

# --- build --------------------------------------------------------------------------------

log "Building release APK"
cmake --build "$BUILD_DIR" --target apk --parallel

UNSIGNED="$BUILD_DIR/android-build/build/outputs/apk/release/android-build-release-unsigned.apk"
if [ ! -f "$UNSIGNED" ]; then
    echo "error: expected unsigned APK not found at $UNSIGNED" >&2
    exit 1
fi

# --- sign ---------------------------------------------------------------------------------

log "Signing APK"
if [ -n "${ORCH_ANDROID_KEYSTORE_PASS:-}" ]; then
    KS_PASS=$ORCH_ANDROID_KEYSTORE_PASS
elif [ -f "$KEYSTORE_PASS_FILE" ]; then
    KS_PASS=$(cat "$KEYSTORE_PASS_FILE")
else
    echo "error: keystore password not found (set ORCH_ANDROID_KEYSTORE_PASS or provide $KEYSTORE_PASS_FILE)" >&2
    exit 1
fi

ALIGNED="$BUILD_DIR/android-build/build/outputs/apk/release/android-build-release-aligned.apk"
SIGNED="$BUILD_DIR/orchestrator-release.apk"

"$ZIPALIGN" -f -p 4 "$UNSIGNED" "$ALIGNED"
ORCH_KS_PASS=$KS_PASS "$APKSIGNER" sign \
    --ks "$KEYSTORE" \
    --ks-key-alias "$KEY_ALIAS" \
    --ks-pass env:ORCH_KS_PASS \
    --key-pass env:ORCH_KS_PASS \
    --out "$SIGNED" \
    "$ALIGNED"
"$APKSIGNER" verify "$SIGNED"
echo "signed: $SIGNED"

# --- install and run ----------------------------------------------------------------------

if [ "${SKIP_INSTALL:-0}" != 1 ]; then
    if ! "$ADB" get-state >/dev/null 2>&1; then
        echo "error: no device connected (adb devices)" >&2
        exit 1
    fi

    log "Installing $PACKAGE"
    if ! "$ADB" install -r "$SIGNED" 2>&1 | tee /tmp/orch-adb-install.$$.log; then
        if grep -q INSTALL_FAILED_UPDATE_INCOMPATIBLE /tmp/orch-adb-install.$$.log; then
            rm -f /tmp/orch-adb-install.$$.log
            if [ "${ORCH_ANDROID_UNINSTALL:-0}" = 1 ]; then
                log "Existing $PACKAGE is signed with a different key; uninstalling"
                "$ADB" uninstall "$PACKAGE"
                "$ADB" install "$SIGNED"
            else
                echo "error: the app already on the device is signed with a different key." >&2
                echo "       Uninstall it once (this clears its stored pairing) and re-run, or re-run with" >&2
                echo "       ORCH_ANDROID_UNINSTALL=1 to uninstall it automatically:" >&2
                echo "         adb uninstall $PACKAGE" >&2
                exit 1
            fi
        else
            rm -f /tmp/orch-adb-install.$$.log
            exit 1
        fi
    else
        rm -f /tmp/orch-adb-install.$$.log
    fi

    if [ "${SKIP_LAUNCH:-0}" != 1 ]; then
        log "Launching $PACKAGE/$ACTIVITY"
        "$ADB" shell am start -n "$PACKAGE/$ACTIVITY"
    fi
fi

log "Done"

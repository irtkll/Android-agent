#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

NDK="$ROOT/.toolchains/android-ndk-r30"
TOOLCHAIN="$NDK/build/cmake/android.toolchain.cmake"
if [ ! -f "$TOOLCHAIN" ]; then
    echo "找不到 NDK toolchain: $TOOLCHAIN" >&2
    exit 2
fi

for ABI in arm64-v8a x86_64; do
    BUILD="$ROOT/build-ipc-android-$ABI"
    cmake -S "$ROOT/bench/ipc" -B "$BUILD" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN" \
        -DANDROID_ABI="$ABI" \
        -DANDROID_PLATFORM=android-26 \
        -DCMAKE_BUILD_TYPE=Release
    cmake --build "$BUILD" --target ipc_android_probe
    echo "probe[$ABI]: $BUILD/ipc_android_probe"
done

ADB="${ADB:-adb}"
DEVICE="${ANDROID_SERIAL:-100.88.189.89:5555}"
if command -v "$ADB" >/dev/null 2>&1 &&
   "$ADB" devices | grep -q "$DEVICE"; then
    "$ADB" -s "$DEVICE" push \
        "$ROOT/build-ipc-android-arm64-v8a/ipc_android_probe" \
        /data/local/tmp/ipc_android_probe >/dev/null
    "$ADB" -s "$DEVICE" shell chmod 755 /data/local/tmp/ipc_android_probe
    "$ADB" -s "$DEVICE" shell /data/local/tmp/ipc_android_probe
else
    echo "设备 $DEVICE 未连接，跳过运行（只完成构建）"
fi

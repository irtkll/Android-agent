#!/usr/bin/env bash
# 构建 ADB 模式 UiAutomation 助手 JAR，并复制到 App assets。
# 助手由设备上的 `app_process ... uiautomator runtest` 以 shell 身份运行；
# App 把 asset 复制到私有目录，shell 用 run-as 复制到 /data/local/tmp。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SRC="$ROOT/platform/android/uiauto"
OUT="$ROOT/build/uiauto"
ASSET_DIR="$ROOT/app/src/main/assets"
ANDROID="$ROOT/.toolchains/sdk/platforms/android-35/android.jar"
JAVA="$ROOT/.toolchains/jdk-21/bin/javac"
D8="$ROOT/.toolchains/sdk/build-tools/36.0.0/d8"

rm -rf "$OUT"
mkdir -p "$OUT/classes" "$OUT/dex"

"$JAVA" -source 8 -target 8 -classpath "$ANDROID" -d "$OUT/classes" \
    "$SRC"/stub/com/android/uiautomator/core/UiDevice.java \
    "$SRC"/stub/com/android/uiautomator/testrunner/UiAutomatorTestCase.java \
    "$SRC"/src/dev/androidagent/uiauto/DeviceAutomation.java

"$D8" --min-api 28 --lib "$ANDROID" --output "$OUT/dex" \
    "$OUT"/classes/dev/androidagent/uiauto/*.class
jar cf "$OUT/device-uiauto.jar" -C "$OUT/dex" classes.dex

mkdir -p "$ASSET_DIR"
cp "$OUT/device-uiauto.jar" "$ASSET_DIR/aa-uiauto.jar"
SIZE="$(wc -c < "$OUT/device-uiauto.jar" | tr -d ' ')"
VERSION="$(sha256sum "$OUT/device-uiauto.jar" | cut -c1-12)"

echo "uiauto jar: $OUT/device-uiauto.jar ($SIZE bytes, $VERSION)"
echo "asset: $ASSET_DIR/aa-uiauto.jar"

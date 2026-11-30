#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

if adb devices 2>/dev/null | grep -q "emulator-5554[[:space:]]*device"; then
    echo "emulator-5554 already running"
else
    mkdir -p build
    nohup "$ANDROID_HOME/emulator/emulator" -avd AndroidAgent \
        -no-window -no-audio -no-snapshot -no-boot-anim \
        -gpu swiftshader_indirect -camera-back none -camera-front none \
        > "$ROOT/build/emulator.log" 2>&1 &
    echo $! > "$ROOT/build/emulator.pid"
    echo "starting emulator, log: $ROOT/build/emulator.log"
fi

adb wait-for-device
for _ in $(seq 1 80); do
    boot="$(adb -s emulator-5554 shell getprop sys.boot_completed 2>/dev/null | tr -d '\r' || true)"
    if [ "$boot" = "1" ]; then
        break
    fi
    sleep 2
done
adb -s emulator-5554 shell input keyevent 82 >/dev/null 2>&1 || true
adb -s emulator-5554 reverse tcp:18080 tcp:18080 >/dev/null 2>&1 || true
echo "emulator ready: $(adb -s emulator-5554 shell getprop ro.build.version.release 2>/dev/null | tr -d '\r')"

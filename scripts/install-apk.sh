#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

mode="${1:-debug}"
if [ "$mode" = "release" ]; then
    apk="$ROOT/app/build/outputs/apk/release/app-release.apk"
else
    apk="$ROOT/app/build/outputs/apk/debug/app-debug.apk"
fi
if [ ! -f "$apk" ]; then
    echo "APK not found: $apk (run scripts/build-android.sh $mode)" >&2
    exit 1
fi
adb install -r "$apk"
adb shell am force-stop dev.androidagent
adb shell am start -n dev.androidagent/dev.androidagent.NativeAgentActivity

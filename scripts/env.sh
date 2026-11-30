#!/usr/bin/env bash
# Source this from anywhere inside the project:
#   source scripts/env.sh
# All toolchains live under .toolchains and nothing is installed system-wide.

ROOT="$(pwd)"
while [ ! -d "$ROOT/.toolchains" ] && [ "$ROOT" != "/" ]; do
    ROOT="$(dirname "$ROOT")"
done
if [ ! -d "$ROOT/.toolchains" ]; then
    echo "env.sh: run this from inside the project directory" >&2
    return 1 2>/dev/null || exit 1
fi

export PROJECT_ROOT="$ROOT"
export JAVA_HOME="$ROOT/.toolchains/jdk-21"
export GRADLE_USER_HOME="$ROOT/.gradle-home"
export ANDROID_HOME="$ROOT/.toolchains/sdk"
export ANDROID_SDK_ROOT="$ANDROID_HOME"
export ANDROID_AVD_HOME="$ROOT/.toolchains/avd"
export ANDROID_USER_HOME="$ROOT/.toolchains/android-home"
export ANDROID_EMULATOR_HOME="$ROOT/.toolchains/emulator-home"
export PATH="$ROOT/.toolchains/cmake/bin:$ROOT/.toolchains:$ANDROID_HOME/platform-tools:$ANDROID_HOME/emulator:$PATH"
mkdir -p "$ANDROID_EMULATOR_HOME"

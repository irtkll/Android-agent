#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

mode="${1:-debug}"
if [ "$mode" != "debug" ] && [ "$mode" != "release" ]; then
    echo "usage: $0 [debug|release]" >&2
    exit 2
fi

cat > local.properties <<EOF
sdk.dir=$ROOT/.toolchains/sdk
cmake.dir=$ROOT/.toolchains/cmake
EOF

"$ROOT/.toolchains/gradle-9.8.2/bin/gradle" :app:assemble"${mode^}" --console=plain

mapfile -t abi_libs < <(
    find app/build/intermediates/stripped_native_libs -path "*/${mode}/*" \
        -name libagent_host_exec.so 2>/dev/null | sort
)
if [ "${#abi_libs[@]}" -gt 0 ]; then
    scripts/检查插件ABI.sh "${abi_libs[@]}"
fi

echo
if [ "$mode" = "debug" ]; then
    echo "APK: $ROOT/app/build/outputs/apk/debug/app-debug.apk"
else
    echo "APK: $ROOT/app/build/outputs/apk/release/app-release.apk"
fi

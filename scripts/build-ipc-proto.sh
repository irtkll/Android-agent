#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

cmake -S bench/ipc -B build-ipc -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-ipc

echo
echo "ipc_proto: $ROOT/build-ipc/ipc_proto"
echo "android probe: $ROOT/build-ipc/ipc_android_probe"

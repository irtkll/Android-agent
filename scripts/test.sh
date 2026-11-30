#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh
HOST_ROOT="${AGENT_HOST_ROOT:-$ROOT/../通用插件宿主}"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DAGENT_HOST_ROOT="$HOST_ROOT" \
    -DAGENT_BUILD_UI=ON -DAGENT_BUILD_TESTS=ON -DAGENT_BUILD_CLI=ON
cmake --build build
cd build
ctest --output-on-failure

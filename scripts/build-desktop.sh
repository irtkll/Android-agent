#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh
HOST_ROOT="${AGENT_HOST_ROOT:-$ROOT/../通用插件宿主}"

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    -DAGENT_HOST_ROOT="$HOST_ROOT" \
    -DAGENT_BUILD_UI=ON -DAGENT_BUILD_TESTS=ON -DAGENT_BUILD_CLI=ON
# 必须构建全部目标：manifest 指向 build/lib 下的插件 .so，只构建宿主会
# 静默复用上一次的旧插件，导致“改了没生效/旧 bug 复现”。
cmake --build build
echo
echo "宿主: $ROOT/build/bin/plugin_host"
echo "插件: $ROOT/build/lib/libagent_plugin_*.so"
echo "清单: $ROOT/build/agent.plugins.json"

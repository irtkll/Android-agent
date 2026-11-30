#!/usr/bin/env bash
# AndroidAgent 集成边界检查：宿主已在同级独立项目中，不能在内核目录里。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HOST_ROOT="${AGENT_HOST_ROOT:-$ROOT/../通用插件宿主}"
cd "$ROOT"

fail() {
    echo "内核边界违规：$*" >&2
    exit 1
}

if [ ! -x "$HOST_ROOT/脚本/检查内核边界.sh" ]; then
    fail "找不到宿主边界检查：$HOST_ROOT"
fi
"$HOST_ROOT/脚本/检查内核边界.sh"

if [ -d "$ROOT/内核" ]; then
    fail 'AndroidAgent 不应再保留本地 内核/ 目录'
fi

if grep -R -q 'AGENT_ROOT}/内核' CMakeLists.txt app/CMakeLists.txt \
        core plugins sdk tests 2>/dev/null; then
    fail 'AndroidAgent 仍有 AGENT_ROOT/内核 引用'
fi

if ! grep -q 'plugin_host_support' app/CMakeLists.txt; then
    fail 'Android 宿主必须链接独立宿主项目的 plugin_host_support'
fi

echo "内核边界：通过"

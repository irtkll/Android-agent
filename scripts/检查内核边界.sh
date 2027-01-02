#!/usr/bin/env bash
# AndroidAgent 集成边界检查：宿主已在同级独立项目中，不能在内核目录里。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

fail() {
    echo "内核边界违规：$*" >&2
    exit 1
}

if [ -d "$ROOT/内核" ]; then
    fail 'AndroidAgent 不应再保留本地 内核/ 目录'
fi

if grep -R -q 'AGENT_ROOT}/内核' CMakeLists.txt app/CMakeLists.txt \
        core plugins sdk tests 2>/dev/null; then
    fail 'AndroidAgent 仍有 AGENT_ROOT/内核 引用'
fi

if ! grep -q 'plugin_host_support_client' app/CMakeLists.txt; then
    fail 'Android 宿主必须链接预编译的 plugin_host_support_client'
fi

echo "内核边界：通过"

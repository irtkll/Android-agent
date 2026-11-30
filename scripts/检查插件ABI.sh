#!/usr/bin/env bash
# AndroidAgent 侧的 ABI 检查入口；规范脚本属于独立宿主项目。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HOST_ROOT="${AGENT_HOST_ROOT:-$ROOT/../通用插件宿主}"

if [ ! -x "$HOST_ROOT/脚本/检查插件ABI.sh" ]; then
    echo "检查插件ABI: 找不到 $HOST_ROOT/脚本/检查插件ABI.sh" >&2
    exit 2
fi

exec "$HOST_ROOT/脚本/检查插件ABI.sh" "$@"

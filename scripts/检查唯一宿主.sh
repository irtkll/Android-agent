#!/usr/bin/env bash
# 唯一宿主与 Android 集成检查：宿主项目只做通用方法转发，
# Android 组合根不得创建插件运行时。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
HOST_ROOT="${AGENT_HOST_ROOT:-$ROOT/../通用插件宿主}"
cd "$ROOT"

fail() {
    echo "唯一宿主违规：$*" >&2
    exit 1
}

if [ ! -x "$HOST_ROOT/脚本/检查唯一宿主.sh" ]; then
    fail "找不到宿主检查：$HOST_ROOT"
fi
"$HOST_ROOT/脚本/检查唯一宿主.sh"

for FILE in platform/android/agent_jni.c platform/android/frontend_android.c; do
    if grep -q 'host\.desktop\|host\.cli' "$FILE"; then
        fail "$FILE 仍注册 host.* 前端"
    fi
done

if grep -q '创建插件运行时(' platform/android/agent_jni.c; then
    fail 'App 进程不得创建插件运行时'
fi
if grep -q '获取代理域' platform/android/agent_jni.c; then
    fail 'Android 宿主装配不得获取代理域'
fi

if grep -q 'agent_plugins_static' app/CMakeLists.txt; then
    fail '生产宿主不得链接 agent_plugins_static'
fi
if ! grep -q 'PLUGIN_HOST_SOURCES' app/CMakeLists.txt; then
    fail 'Android 宿主必须使用 PLUGIN_HOST_SOURCES'
fi

if grep -q '种子插件' platform/android/agent_jni.c; then
    fail 'Android 仍硬编码插件列表'
fi
if ! test -f app/src/main/assets/agent.plugins.json; then
    fail '缺少 Android 单一插件清单 assets/agent.plugins.json'
fi

for FILE in plugins/agent.plugins.json app/src/main/assets/agent.plugins.json; do
    if grep -q '"process"' "$FILE"; then
        fail "$FILE 仍有 process 字段；宿主应无条件 fork"
    fi
done

if grep -R -q '创建插件运行时(' ui tools platform/android \
        --include='*.c' --include='*.h' 2>/dev/null; then
    fail '旧 UI/CLI/Android 组合根仍在创建插件运行时'
fi

PROCESS_FILES=(sdk/plugin_client/transport.c
               sdk/plugin_client/remote_codec.c
               sdk/plugin_client/process_client.c
               plugins/builtin/agent_core.c)
for FILE in "${PROCESS_FILES[@]}"; do
    for FORBIDDEN in 'futex_waitv' 'epoll' 'eventfd' 'io_uring' \
                     'socketpair' '自旋' 'pause' 'yield' 'pkey' 'MPK'; do
        if grep -q "$FORBIDDEN" "$FILE"; then
            fail "$FILE 仍包含旧实现/自旋/MPK: $FORBIDDEN"
        fi
    done
done

echo "唯一宿主：通过"

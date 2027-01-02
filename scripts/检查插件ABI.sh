#!/usr/bin/env bash
# 进程插件 ABI 检查（本地实现，不依赖宿主源码项目）。
#   宿主模式：宿主二进制不得导出内核内部符号或插件入口。
#   插件模式：插件 .so 必须导出 插件客户端_运行 和 ag_plugin_metadata。
# 用法：
#   检查插件ABI.sh <二进制> [更多二进制...]
#   检查插件ABI.sh --plugin <插件.so> [更多插件.so...]
set -euo pipefail

usage() {
    echo "用法: $0 [--plugin] <二进制> [更多二进制...]" >&2
    exit 2
}
[ "$#" -gt 0 ] || usage
MODE=host
if [ "${1:-}" = "--plugin" ]; then
    MODE=plugin
    shift
fi
[ "$#" -gt 0 ] || usage
if ! command -v nm >/dev/null 2>&1; then
    echo "检查插件ABI: 缺少 nm" >&2
    exit 2
fi

failed=0
for target in "$@"; do
    if [ ! -f "$target" ]; then
        echo "检查插件ABI: 文件不存在: $target" >&2
        failed=1
        continue
    fi
    symbols=$(nm -D --defined-only "$target" 2>/dev/null | awk '{print $3}')
    if [ "$MODE" = plugin ]; then
        if ! printf '%s\n' "$symbols" | grep -qx '插件客户端_运行'; then
            echo "进程插件 ABI 违规: $target 缺少 插件客户端_运行" >&2
            failed=1
        fi
        if ! printf '%s\n' "$symbols" | grep -qx 'ag_plugin_metadata'; then
            echo "进程插件 ABI 违规: $target 缺少 ag_plugin_metadata" >&2
            failed=1
        fi
        continue
    fi
    pattern='^(插件表_|上下文_|依赖_|使用记录_|效果_|插件使用_|内存管理_|内核内存_|扫描插件目录$|扫描动态插件目录$|释放插件路径列表$|释放插件文件列表$|创建宿主$|运行宿主$|销毁宿主$|宿主插件数量$|宿主插件标识$|宿主插件状态$|初始化宿主配置$|释放宿主配置$|读取宿主配置$|解析宿主配置文本$|追加宿主插件$|追加宿主禁用插件$|初始化插件运行时$|注册插件$|注册插件带句柄$|启用插件$|停用插件$|重载插件$|卸载插件$|加载插件$|插件已注册$|插件已启用$|取插件状态$|运行时插件|遍历运行时插件冲突$|进程插件_|执行代理管理方法$|执行插件管理方法|插件管理CLI_)'
    hit=$(printf '%s\n' "$symbols" | grep -E "$pattern" || true)
    if [ -n "$hit" ]; then
        echo "插件 ABI 违规: $target 导出了内核内部符号:" >&2
        printf '%s\n' "$hit" | sed 's/^/  /' >&2
        failed=1
    fi
    if printf '%s\n' "$symbols" | grep -qx '插件客户端_运行'; then
        echo "插件 ABI 违规: $target 不应导出 插件客户端_运行" >&2
        failed=1
    fi
    if printf '%s\n' "$symbols" | grep -qx 'ag_plugin_metadata'; then
        echo "插件 ABI 违规: $target 不应导出 ag_plugin_metadata" >&2
        failed=1
    fi
done
if [ "$failed" -ne 0 ]; then
    exit 1
fi
if [ "$MODE" = plugin ]; then
    echo "进程插件 ABI：通过"
else
    echo "插件 ABI：通过"
fi

#!/usr/bin/env bash
# 生成 UiAutomation 助手 JAR 的内嵌 base64 兜底头文件。
# 仅当 run-as / 外部私有目录都不可读时使用；正常部署仍然优先复制文件。
set -euo pipefail
INPUT="${1:?input jar}"
OUTPUT="${2:?output header}"
mkdir -p "$(dirname "$OUTPUT")"

TMP="${OUTPUT}.tmp"
{
    printf '/* 自动生成，勿手改；由 scripts/gen-uiauto-data.sh 生成。 */\n'
    printf 'static const char 界面助手BASE64[] =\n'
    # fold 保证每一行都是独立的 C 字符串字面量，最终由编译器拼接。
    base64 "$INPUT" | tr -d '\n' | fold -w 6000 | sed 's/^/"/; s/$/"/'
    printf ';\n'
} > "$TMP"
mv "$TMP" "$OUTPUT"

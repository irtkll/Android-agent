#!/bin/sh
# 独立验证 builtin.provider.anthropic 的流式协议。
# 不接入共享 CMake：直接使用已构建的 agentcore/yyjson/mbedtls 静态库。
set -eu

ROOT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BUILD_DIR=${1:-"$ROOT_DIR/build"}

if [ ! -f "$BUILD_DIR/core/libagentcore.a" ] || \
   [ ! -f "$BUILD_DIR/libyyjson.a" ]; then
    echo "缺少构建产物：$BUILD_DIR/core/libagentcore.a 或 $BUILD_DIR/libyyjson.a" >&2
    echo "请先运行 ./scripts/build-desktop.sh 或 cmake --build $BUILD_DIR" >&2
    exit 1
fi

OUT_DIR=${TMPDIR:-/tmp}
CC_BIN=${CC:-cc}

"$CC_BIN" -std=c23 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -I "$ROOT_DIR/core/include" \
    -I "$ROOT_DIR/core/src" \
    -I "$ROOT_DIR/third_party/yyjson/src" \
    -I "$ROOT_DIR/plugins/builtin" \
    -I "$ROOT_DIR/tests" \
    "$ROOT_DIR/tests/test_anthropic_mock.c" \
    "$ROOT_DIR/plugins/builtin/provider_anthropic.c" \
    "$ROOT_DIR/plugins/builtin/provider_openai.c" \
    "$BUILD_DIR/core/libagentcore.a" \
    "$BUILD_DIR/libyyjson.a" \
    "$BUILD_DIR/mbedtls/library/libmbedtls.a" \
    "$BUILD_DIR/mbedtls/library/libmbedx509.a" \
    "$BUILD_DIR/mbedtls/library/libmbedcrypto.a" \
    -lpthread -ldl -lm \
    -o "$OUT_DIR/test_anthropic_mock"

"$OUT_DIR/test_anthropic_mock"

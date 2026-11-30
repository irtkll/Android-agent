#!/usr/bin/env bash
# 独立检查点 harness：不修改 CMake，直接编译 checkpoint.c 并链接现有内核静态库。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${BUILD_DIR:-$ROOT/build}"
CC="${CC:-cc}"

if [ ! -f "$BUILD/core/libagentcore.a" ] || [ ! -f "$BUILD/libyyjson.a" ]; then
    echo "missing build artifacts under $BUILD; run ./scripts/test.sh once first" >&2
    exit 1
fi

OUT="$BUILD/test_checkpoints"
"$CC" -std=c23 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g \
    -I"$ROOT/core/include" \
    -I"$ROOT/core/src" \
    -I"$ROOT/third_party/yyjson/src" \
    -I"$ROOT/plugins/builtin" \
    -I"$ROOT/tests" \
    "$ROOT/tests/test_checkpoints.c" \
    "$ROOT/plugins/builtin/checkpoint.c" \
    "$BUILD/plugins/libagent_builtin.a" \
    "$BUILD/core/libagentcore.a" \
    "$BUILD/libyyjson.a" \
    "$BUILD/mbedtls/library/libmbedtls.a" \
    "$BUILD/mbedtls/library/libmbedx509.a" \
    "$BUILD/mbedtls/library/libmbedcrypto.a" \
    -lpthread -ldl -lm \
    -o "$OUT"

cd "$ROOT"
"$OUT"

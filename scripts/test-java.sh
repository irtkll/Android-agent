#!/usr/bin/env bash
# 纯 JVM 的 ChatReducer 回放测试：不依赖 Android/Gradle。
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT

"$JAVA_HOME/bin/javac" -d "$OUT" \
    app/src/main/java/dev/androidagent/Message.java \
    app/src/main/java/dev/androidagent/ChatEvent.java \
    app/src/main/java/dev/androidagent/ChatState.java \
    app/src/main/java/dev/androidagent/ChatReducer.java \
    tests/java/org/json/JSONObject.java \
    tests/java/ChatReducerTest.java
"$JAVA_HOME/bin/java" -cp "$OUT" dev.androidagent.ChatReducerTest

#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
source scripts/env.sh

if [ ! -f build/build.ninja ]; then
    cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug -DAGENT_BUILD_UI=OFF >/dev/null
fi
cmake --build build --target agent-mock-server >/dev/null
if [ -f build/mock-server.pid ] && kill -0 "$(cat build/mock-server.pid)" 2>/dev/null; then
    kill "$(cat build/mock-server.pid)" || true
    sleep 0.2
fi
nohup "$ROOT/build/bin/agent-mock-server" 18080 > "$ROOT/build/mock-server.log" 2>&1 &
echo $! > "$ROOT/build/mock-server.pid"
sleep 0.3
cat "$ROOT/build/mock-server.log"
echo "host port 18080; in emulator use http://127.0.0.1:18080 after adb reverse"

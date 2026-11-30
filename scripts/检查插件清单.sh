#!/usr/bin/env bash
# 检查 manifest 里每个插件路径都指向真实文件，避免构建/运行到旧目录。
set -euo pipefail
MANIFEST="${1:-}"
if [ -z "$MANIFEST" ] || [ ! -f "$MANIFEST" ]; then
    echo "用法: $0 <agent.plugins.json>" >&2
    exit 2
fi
python3 -I - "$MANIFEST" <<'PY'
import json, os, sys

path = os.path.abspath(sys.argv[1])
root = os.path.dirname(path)
with open(path, encoding="utf-8") as f:
    doc = json.load(f)

plugins = doc.get("plugins", [])
if not isinstance(plugins, list):
    print("manifest: plugins 必须是数组", file=sys.stderr)
    sys.exit(1)

ids = set()
missing = []
for item in plugins:
    if not isinstance(item, dict):
        print("manifest: plugins 条目必须是对象", file=sys.stderr)
        sys.exit(1)
    pid = item.get("id")
    if not pid:
        print("manifest: 插件缺少 id", file=sys.stderr)
        sys.exit(1)
    if pid in ids:
        print(f"manifest: 重复插件 id: {pid}", file=sys.stderr)
        sys.exit(1)
    ids.add(pid)
    p = item.get("path")
    if not p:
        print(f"manifest: {pid} 缺少 path", file=sys.stderr)
        sys.exit(1)
    if not os.path.isabs(p):
        p = os.path.join(root, p)
    if not os.path.isfile(p):
        missing.append((pid, p))

if missing:
    for pid, p in missing:
        print(f"manifest: {pid} 路径不存在: {p}", file=sys.stderr)
    sys.exit(1)
print(f"manifest ok: {len(plugins)} plugins")
PY

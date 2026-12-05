#!/usr/bin/env python3
"""校验 Android 插件清单里的声明式 settings，防止 UI 与插件配置漂移。"""
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "app/src/main/assets/agent.plugins.json"

CONFIG_TYPES = {"toggle", "workspace_allow"}
FIELD_TYPES = {"text", "number", "choice"}


def fail(message):
    print(f"plugin settings: {message}", file=sys.stderr)
    raise SystemExit(1)


def main():
    try:
        data = json.loads(MANIFEST.read_text(encoding="utf-8"))
    except Exception as error:
        fail(f"cannot parse {MANIFEST}: {error}")
    plugins = data.get("plugins")
    if not isinstance(plugins, list):
        fail("plugins must be an array")
    for plugin in plugins:
        if not isinstance(plugin, dict):
            fail("plugin entry must be an object")
        settings = plugin.get("settings")
        if settings is None:
            continue
        pid = plugin.get("id", "?")
        if not isinstance(settings, dict):
            fail(f"{pid}: settings must be an object")
        if not isinstance(settings.get("title"), str) or not settings["title"]:
            fail(f"{pid}: settings.title is required")
        if not isinstance(settings.get("description", ""), str):
            fail(f"{pid}: settings.description must be a string")
        config = settings.get("config")
        if config is not None:
            if not isinstance(config, list):
                fail(f"{pid}: config must be an array")
            for item in config:
                if not isinstance(item, dict):
                    fail(f"{pid}: config item must be an object")
                key = item.get("key")
                kind = item.get("type")
                if not isinstance(key, str) or not key:
                    fail(f"{pid}: config key is required")
                if kind not in CONFIG_TYPES:
                    fail(f"{pid}: unsupported config type {kind!r}")
                if kind == "workspace_allow":
                    if item.get("default", "") != "":
                        fail(f"{pid}: workspace_allow default must be empty")
                elif not isinstance(item.get("default", False), bool):
                    fail(f"{pid}: toggle default must be boolean")
                if "confirm" in item and not isinstance(item["confirm"], str):
                    fail(f"{pid}: confirm must be a string")
        document = settings.get("file")
        if document is not None:
            if not isinstance(document, dict):
                fail(f"{pid}: file must be an object")
            if not isinstance(document.get("path"), str) or not document["path"]:
                fail(f"{pid}: file.path is required")
            fields = document.get("fields")
            if not isinstance(fields, list) or not fields:
                fail(f"{pid}: file.fields must be a non-empty array")
            for field in fields:
                if not isinstance(field, dict):
                    fail(f"{pid}: file field must be an object")
                key = field.get("key")
                kind = field.get("type", "text")
                if not isinstance(key, str) or not key:
                    fail(f"{pid}: file field key is required")
                if kind not in FIELD_TYPES:
                    fail(f"{pid}: unsupported field type {kind!r} ({key})")
                if kind == "choice":
                    options = field.get("options")
                    if not isinstance(options, list) or not options:
                        fail(f"{pid}: choice {key} needs options")
                    if "default" in field and field["default"] not in options:
                        fail(f"{pid}: choice {key} default is not in options")
                if "array" in field and not isinstance(field["array"], bool):
                    fail(f"{pid}: array must be boolean ({key})")
                if "required" in field and not isinstance(field["required"], bool):
                    fail(f"{pid}: required must be boolean ({key})")
    # MCP 的具体键必须与插件读取的键一致。
    mcp = next((p for p in plugins if p.get("id") == "mcp"), None)
    if mcp and isinstance(mcp.get("settings"), dict):
        config = mcp["settings"].get("config") or []
        keys = {item.get("key") for item in config if isinstance(item, dict)}
        if "allowed_workspace" not in keys:
            fail("mcp: settings must declare allowed_workspace")
        if "allow_workspace_servers" in keys:
            fail("mcp: legacy allow_workspace_servers must not remain")
    print("plugin settings: ok")


if __name__ == "__main__":
    main()

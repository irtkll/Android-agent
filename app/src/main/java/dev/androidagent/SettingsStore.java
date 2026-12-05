package dev.androidagent;

import android.content.Context;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardCopyOption;
import java.util.function.Supplier;

/**
 * 声明式设置的持久化入口。
 *
 * UI 只负责渲染和事件；宿主插件配置、工作区文档和仅用于 UI 状态的偏好
 * 都从这里读写。工作区文档写入使用临时文件原子替换，解析失败返回 null，
 * 绝不用空对象覆盖损坏文件。
 */
final class SettingsStore {
    private static final String 偏好前缀 = "plugin_settings_";

    private final Context 上下文;
    private final Supplier<String> 工作区;

    SettingsStore(Context 上下文, Supplier<String> 工作区) {
        this.上下文 = 上下文;
        this.工作区 = 工作区;
    }

    JSONObject 读取清单() {
        try {
            File 文件 = new File(上下文.getFilesDir(), "plugins.json");
            if (!文件.isFile()) {
                return null;
            }
            return new JSONObject(读取文本(文件));
        } catch (Exception 异常) {
            return null;
        }
    }

    JSONObject 读取偏好(String 插件标识) {
        try {
            return new JSONObject(AgentRuntimeHost.preferences(上下文)
                    .getString(偏好前缀 + 插件标识, "{}"));
        } catch (Exception 异常) {
            return new JSONObject();
        }
    }

    void 保存偏好(String 插件标识, JSONObject 值) {
        AgentRuntimeHost.preferences(上下文).edit()
                .putString(偏好前缀 + 插件标识, 值.toString()).apply();
    }

    void 保存键值(String 插件标识, String 键, Object 值) {
        JSONObject 当前 = 读取偏好(插件标识);
        try {
            当前.put(键, 值);
        } catch (JSONException ignored) {
        }
        保存偏好(插件标识, 当前);
    }

    /** 宿主配置 read → merge → write；返回宿主原始响应。 */
    String 合并宿主配置(String 插件标识, JSONObject 表单) {
        String 当前文本 = AgentBridge.nativePluginConfigGet(插件标识);
        JSONObject 合并 = new JSONObject();
        if (当前文本 != null) {
            try {
                JSONObject 当前 = new JSONObject(当前文本);
                if (!当前.has("ok") || 当前.optBoolean("ok", true)) {
                    合并 = 当前;
                }
            } catch (Exception ignored) {
            }
        }
        try {
            java.util.Iterator<String> 键 = 表单.keys();
            while (键.hasNext()) {
                String 名称 = 键.next();
                合并.put(名称, 表单.opt(名称));
            }
        } catch (JSONException ignored) {
        }
        return AgentBridge.nativePluginConfig(插件标识, 合并.toString());
    }

    /** 读取工作区文档；损坏/不可读返回 null，由 UI 停止编辑。 */
    JSONObject 读取文档(String 路径) {
        try {
            File 文件 = new File(工作区.get(), 路径);
            if (!文件.isFile()) {
                return new JSONObject();
            }
            return new JSONObject(读取文本(文件));
        } catch (Exception 异常) {
            return null;
        }
    }

    /** 读取并补齐条目数组；文档损坏返回 null。 */
    JSONObject 文档根(String 路径, String 数组键) {
        JSONObject 根 = 读取文档(路径);
        if (根 == null) {
            return null;
        }
        if (根.optJSONArray(数组键) == null) {
            try {
                根.put(数组键, new org.json.JSONArray());
            } catch (JSONException ignored) {
            }
        }
        return 根;
    }

    boolean 写入文档(String 路径, JSONObject 根) {
        try {
            File 文件 = new File(工作区.get(), 路径);
            File 目录 = 文件.getParentFile();
            if (目录 == null || (!目录.isDirectory() && !目录.mkdirs())) {
                return false;
            }
            File 临时 = new File(目录, 文件.getName() + ".tmp");
            Files.write(临时.toPath(), 根.toString(2).getBytes(
                    StandardCharsets.UTF_8));
            try {
                Files.move(临时.toPath(), 文件.toPath(),
                        StandardCopyOption.REPLACE_EXISTING,
                        StandardCopyOption.ATOMIC_MOVE);
            } catch (Exception 异常) {
                Files.move(临时.toPath(), 文件.toPath(),
                        StandardCopyOption.REPLACE_EXISTING);
            }
            return true;
        } catch (Exception 异常) {
            return false;
        }
    }

    private static String 读取文本(File 文件) throws Exception {
        return new String(Files.readAllBytes(文件.toPath()),
                StandardCharsets.UTF_8);
    }
}

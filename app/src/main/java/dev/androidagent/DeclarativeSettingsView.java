package dev.androidagent;

import android.app.Activity;
import android.content.Context;
import android.graphics.Color;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.button.MaterialButton;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;
import com.google.android.material.materialswitch.MaterialSwitch;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * 通用声明式插件设置视图。
 *
 * MCP 等能力插件只在 Android 插件清单的 settings 中描述开关和文件列表，
 * 这里统一渲染，不再为每个插件写一套 Java。复杂交互（聊天、设备配对）
 * 不属于这一层，仍保留在各自的 Java 组件里。
 */
public final class DeclarativeSettingsView extends LinearLayout {
    public interface 工作区提供者 {
        String 工作区();
    }

    private final Activity 宿主;
    private final 工作区提供者 工作区;
    private final SettingsStore 存储;
    private final Handler 主线程 = new Handler(Looper.getMainLooper());
    private final ExecutorService 执行器 = Executors.newSingleThreadExecutor();
    private final LinearLayout 列表;
    private boolean 更新开关;

    public DeclarativeSettingsView(Activity 宿主, 工作区提供者 工作区) {
        super(宿主);
        this.宿主 = 宿主;
        this.工作区 = 工作区;
        this.存储 = new SettingsStore(宿主, 工作区::工作区);
        setOrientation(VERTICAL);
        TextView 标题 = SettingsUiKit.小节标题(this, 宿主, "插件设置");
        标题.setPadding(0, SettingsUiKit.dp(宿主, 14), 0,
                SettingsUiKit.dp(宿主, 6));
        SettingsUiKit.说明(this, 宿主,
                "由插件在清单中声明 settings；通用渲染器负责开关和文件列表。");
        列表 = new LinearLayout(宿主);
        列表.setOrientation(VERTICAL);
        addView(列表, new LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
    }

    public void 刷新() {
        执行器.execute(() -> {
            JSONObject 清单 = 存储.读取清单();
            JSONArray 插件 = 清单 == null ? null : 清单.optJSONArray("plugins");
            主线程.post(() -> 渲染(插件));
        });
    }

    private void 渲染(JSONArray 插件) {
        列表.removeAllViews();
        if (插件 == null) {
            return;
        }
        for (int 索引 = 0; 索引 < 插件.length(); 索引++) {
            JSONObject 项 = 插件.optJSONObject(索引);
            JSONObject 设置 = 项 == null ? null : 项.optJSONObject("settings");
            if (设置 != null) {
                渲染插件(项.optString("id", ""), 设置);
            }
        }
    }

    private void 渲染插件(String 标识, JSONObject 设置) {
        if (标识.isEmpty()) {
            return;
        }
        TextView 标题 = SettingsUiKit.文本(宿主, 设置.optString("title", 标识), 12.5f, SettingsUiKit.正文(宿主));
        标题.setPadding(0, SettingsUiKit.dp(宿主, 10), 0, SettingsUiKit.dp(宿主, 2));
        列表.addView(标题);
        String 描述 = 设置.optString("description", "");
        if (!描述.isEmpty()) {
            列表.addView(SettingsUiKit.文本(宿主, 描述, 11.5f, SettingsUiKit.次要(宿主)));
        }
        TextView 状态 = SettingsUiKit.文本(宿主, "", 11.5f, SettingsUiKit.次要(宿主));
        JSONObject 值 = 存储.读取偏好(标识);
        JSONArray 配置 = 设置.optJSONArray("config");
        if (配置 != null) {
            for (int 索引 = 0; 索引 < 配置.length(); 索引++) {
                JSONObject 字段 = 配置.optJSONObject(索引);
                if (字段 == null) {
                    continue;
                }
                String 类型 = 字段.optString("type", "");
                if ("toggle".equals(类型) ||
                        "workspace_allow".equals(类型)) {
                    渲染开关(标识, 设置, 字段, 值, 状态);
                }
            }
        }
        列表.addView(状态);
        JSONObject 文件 = 设置.optJSONObject("file");
        if (文件 != null) {
            渲染文件(标识, 设置, 文件, 状态);
        }
    }

    private void 渲染开关(String 标识, JSONObject 设置, JSONObject 字段,
                           JSONObject 值, TextView 状态) {
        String 键 = 字段.optString("key", "");
        if (键.isEmpty()) {
            return;
        }
        boolean 是工作区 = "workspace_allow".equals(
                字段.optString("type", ""));
        String 当前工作区 = 工作区.工作区();
        boolean 选中 = 是工作区
                ? 当前工作区.equals(值.optString(键,
                字段.optString("default", "")))
                : 值.optBoolean(键, 字段.optBoolean("default", false));
        MaterialSwitch 开关 = SettingsUiKit.开关行(列表, 宿主,
                字段.optString("title", 键), 选中, true, null);
        开关.setOnCheckedChangeListener((button, checked) -> {
            if (更新开关) {
                return;
            }
            String 确认 = 字段.optString("confirm", "");
            if (checked && !确认.isEmpty()) {
                更新开关 = true;
                开关.setChecked(false);
                更新开关 = false;
                new MaterialAlertDialogBuilder(宿主)
                        .setTitle(字段.optString("title", 键))
                        .setMessage(确认)
                        .setPositiveButton("允许", (dialog, which) -> {
                            更新开关 = true;
                            开关.setChecked(true);
                            更新开关 = false;
                            if (是工作区) {
                                存储.保存键值(标识, 键, 当前工作区);
                            } else {
                                存储.保存键值(标识, 键, true);
                            }
                            应用配置(标识, 设置, 状态);
                        })
                        .setNegativeButton("取消", null)
                        .show();
                return;
            }
            if (是工作区) {
                存储.保存键值(标识, 键, checked ? 当前工作区 : "");
            } else {
                存储.保存键值(标识, 键, checked);
            }
            应用配置(标识, 设置, 状态);
        });
    }

    private void 应用配置(String 标识, JSONObject 设置, TextView 状态) {
        JSONObject 配置 = new JSONObject();
        JSONObject 值 = 存储.读取偏好(标识);
        JSONArray 配置项 = 设置.optJSONArray("config");
        if (配置项 != null) {
            for (int 索引 = 0; 索引 < 配置项.length(); 索引++) {
                JSONObject 字段 = 配置项.optJSONObject(索引);
                if (字段 == null) {
                    continue;
                }
                String 键 = 字段.optString("key", "");
                if (键.isEmpty()) {
                    continue;
                }
                try {
                    String 类型 = 字段.optString("type", "");
                    if ("toggle".equals(类型)) {
                        配置.put(键, 值.optBoolean(键,
                                字段.optBoolean("default", false)));
                    } else if ("workspace_allow".equals(类型)) {
                        配置.put(键, 值.optString(键,
                                字段.optString("default", "")));
                    }
                } catch (JSONException ignored) {
                }
            }
        }
        状态.setText("正在应用插件配置…");
        final JSONObject 表单 = 配置;
        执行器.execute(() -> {
            String 结果 = 存储.合并宿主配置(标识, 表单);
            String 消息 = 解析结果(结果, 标识);
            主线程.post(() -> 状态.setText(消息));
        });
    }

    private String 解析结果(String 结果, String 标识) {
        if (结果 == null) {
            return "插件配置：宿主无响应";
        }
        try {
            JSONObject 对象 = new JSONObject(结果);
            return 对象.optBoolean("ok", false)
                    ? "插件配置已应用（" + 标识 + "）"
                    : "插件配置失败：" + 对象.optString("error", "未知错误");
        } catch (Exception 异常) {
            return "插件配置返回无法解析";
        }
    }

    private void 渲染文件(String 标识, JSONObject 设置,
                           JSONObject 文件, TextView 状态) {
        String 路径 = 文件.optString("path", "");
        String 数组键 = 文件.optString("item_key", "servers");
        JSONArray 字段定义 = 文件.optJSONArray("fields");
        if (路径.isEmpty() || 字段定义 == null) {
            return;
        }
        JSONObject 根 = 存储.读取文档(路径);
        if (根 == null) {
            列表.addView(SettingsUiKit.文本(宿主,
                    "无法解析 " + 路径 + "，为避免覆盖原文件已停止编辑",
                    11.5f, SettingsUiKit.次要(宿主)));
            return;
        }
        JSONArray 数组 = 根.optJSONArray(数组键);
        if (数组 == null) {
            数组 = new JSONArray();
        }
        列表.addView(SettingsUiKit.文本(宿主, 文件.optString("title", "条目"), 11.5f, SettingsUiKit.次要(宿主)));
        if (数组.length() == 0) {
            列表.addView(SettingsUiKit.文本(宿主, "还没有服务器",
                    11.5f, SettingsUiKit.次要(宿主)));
        }
        for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
            JSONObject 项 = 数组.optJSONObject(索引);
            if (项 == null) {
                continue;
            }
            LinearLayout 行 = new LinearLayout(宿主);
            行.setGravity(Gravity.CENTER_VERTICAL);
            String 主 = 项.optString("name", 项.optString(
                    字段定义.optJSONObject(0).optString("key", ""), "未命名"));
            String 副 = 项.optString("transport",
                    项.has("url") ? "http" : "stdio");
            行.addView(SettingsUiKit.文本(宿主, 主 + " · " + 副, 11.5f, SettingsUiKit.正文(宿主)),
                    new LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
            final int 目标 = 索引;
            MaterialButton 编辑 = SettingsUiKit.按钮(宿主, "编辑");
            编辑.setOnClickListener(v -> 编辑条目(
                    标识, 设置, 文件, 目标, 状态));
            行.addView(编辑);
            MaterialButton 删除 = SettingsUiKit.按钮(宿主, "删除");
            删除.setOnClickListener(v -> 删除条目(
                    标识, 设置, 文件, 目标, 状态));
            行.addView(删除);
            列表.addView(行);
        }
        MaterialButton 添加 = SettingsUiKit.按钮(宿主, 文件.optString("add", "添加条目"));
        添加.setOnClickListener(v -> 编辑条目(
                标识, 设置, 文件, -1, 状态));
        列表.addView(添加);
    }

    private void 编辑条目(String 标识, JSONObject 设置, JSONObject 文件,
                           int 索引, TextView 状态) {
        String 路径 = 文件.optString("path", "");
        String 数组键 = 文件.optString("item_key", "servers");
        JSONArray 字段定义 = 文件.optJSONArray("fields");
        if (路径.isEmpty() || 字段定义 == null) {
            return;
        }
        JSONObject 根 = 存储.文档根(路径, 数组键);
        if (根 == null) {
            Toast.makeText(宿主, "无法解析 " + 路径 + "，未覆盖原文件",
                    Toast.LENGTH_LONG).show();
            return;
        }
        JSONArray 数组 = 根.optJSONArray(数组键);
        JSONObject 已有 = 数组 != null && 索引 >= 0 && 索引 < 数组.length()
                ? 数组.optJSONObject(索引) : null;
        final JSONObject 原项 = 已有;
        LinearLayout 内容 = new LinearLayout(宿主);
        内容.setOrientation(VERTICAL);
        内容.setPadding(SettingsUiKit.dp(宿主, 20), 0, SettingsUiKit.dp(宿主, 20), 0);
        EditText[] 输入 = new EditText[字段定义.length()];
        for (int 位 = 0; 位 < 字段定义.length(); 位++) {
            JSONObject 字段 = 字段定义.optJSONObject(位);
            if (字段 == null) {
                continue;
            }
            String 键 = 字段.optString("key", "");
            Object 值 = 原项 == null ? null : 原项.opt(键);
            String 文本 = "";
            if (值 instanceof JSONArray) {
                JSONArray 序列 = (JSONArray) 值;
                for (int 项 = 0; 项 < 序列.length(); 项++) {
                    if (项 > 0) 文本 += " ";
                    文本 += 序列.optString(项, "");
                }
            } else if (值 != null && 值 != JSONObject.NULL) {
                文本 = String.valueOf(值);
            } else if (字段.has("default")) {
                文本 = 字段.optString("default", "");
            }
            输入[位] = SettingsUiKit.字段(内容, 宿主,
                    字段.optString("title", 字段.optString("key", "")),
                    "", 文本, false, false);
            if ("choice".equals(字段.optString("type", ""))) {
                JSONArray 选项 = 字段.optJSONArray("options");
                if (选项 != null) 输入[位].setHint(选项.toString());
            }
        }
        ScrollView 滚动 = new ScrollView(宿主);
        滚动.addView(内容);
        androidx.appcompat.app.AlertDialog 对话框 =
                new MaterialAlertDialogBuilder(宿主)
                        .setTitle(索引 >= 0 ? "编辑条目" : 文件.optString(
                                "add", "添加条目"))
                        .setView(滚动)
                        .setPositiveButton("保存", null)
                        .setNegativeButton("取消", null)
                        .create();
        /* 校验失败时保留对话框和已填内容，不能像默认按钮那样直接关闭。 */
        对话框.setOnShowListener(忽略 -> 对话框.getButton(
                androidx.appcompat.app.AlertDialog.BUTTON_POSITIVE)
                .setOnClickListener(v -> {
                    if (保存条目(标识, 设置, 路径, 数组键, 字段定义,
                            索引, 原项, 输入, 状态)) {
                        对话框.dismiss();
                        刷新();
                    }
                }));
        对话框.show();
    }

    private boolean 保存条目(String 标识, JSONObject 设置, String 路径,
                              String 数组键, JSONArray 字段定义, int 索引,
                              JSONObject 原项, EditText[] 输入,
                              TextView 状态) {
        JSONObject 根 = 存储.文档根(路径, 数组键);
        if (根 == null) {
            return false;
        }
        JSONArray 数组 = 根.optJSONArray(数组键);
        JSONObject 新项;
        try {
            新项 = 原项 == null ? new JSONObject()
                    : new JSONObject(原项.toString());
            for (int 位 = 0; 位 < 字段定义.length(); 位++) {
                JSONObject 字段 = 字段定义.optJSONObject(位);
                if (字段 == null || 输入[位] == null) {
                    continue;
                }
                String 键 = 字段.optString("key", "");
                String 文本 = 输入[位].getText().toString().trim();
                if (文本.isEmpty()) {
                    if (字段.optBoolean("required", false)) {
                        Toast.makeText(宿主, "请填写 "
                                + 字段.optString("title", 键),
                                Toast.LENGTH_SHORT).show();
                        return false;
                    }
                    新项.remove(键);
                    continue;
                }
                if (字段.optBoolean("array", false)) {
                    JSONArray 序列 = new JSONArray();
                    for (String 段 : 文本.split("\\s+")) {
                        if (!段.isEmpty()) 序列.put(段);
                    }
                    新项.put(键, 序列);
                } else if ("number".equals(字段.optString("type", ""))) {
                    新项.put(键, Long.parseLong(文本));
                } else if ("choice".equals(字段.optString("type", ""))) {
                    JSONArray 选项 = 字段.optJSONArray("options");
                    boolean 合法 = false;
                    if (选项 != null) {
                        for (int 项 = 0; 项 < 选项.length(); 项++) {
                            if (文本.equals(选项.optString(项))) {
                                合法 = true;
                            }
                        }
                    }
                    if (!合法) {
                        Toast.makeText(宿主, "可选值：" + (选项 == null
                                ? "" : 选项.toString()), Toast.LENGTH_SHORT).show();
                        return false;
                    }
                    新项.put(键, 文本);
                } else {
                    新项.put(键, 文本);
                }
            }
            if (数组 == null) {
                数组 = new JSONArray();
                根.put(数组键, 数组);
            }
            if (索引 >= 0 && 索引 < 数组.length()) {
                数组.put(索引, 新项);
            } else {
                数组.put(新项);
            }
        } catch (Exception 异常) {
            Toast.makeText(宿主, "保存失败：" + 异常.getMessage(),
                    Toast.LENGTH_LONG).show();
            return false;
        }
        if (!存储.写入文档(路径, 根)) {
            Toast.makeText(宿主, "无法写入 " + 路径, Toast.LENGTH_LONG).show();
            return false;
        }
        应用配置(标识, 设置, 状态);
        return true;
    }

    private void 删除条目(String 标识, JSONObject 设置, JSONObject 文件,
                           int 索引, TextView 状态) {
        String 路径 = 文件.optString("path", "");
        String 数组键 = 文件.optString("item_key", "servers");
        new MaterialAlertDialogBuilder(宿主)
                .setTitle("删除条目？")
                .setPositiveButton("删除", (dialog, which) -> {
                    JSONObject 根 = 存储.文档根(路径, 数组键);
                    if (根 == null) {
                        Toast.makeText(宿主, "无法解析 " + 路径,
                                Toast.LENGTH_LONG).show();
                        return;
                    }
                    JSONArray 数组 = 根.optJSONArray(数组键);
                    if (数组 != null && 索引 >= 0 && 索引 < 数组.length()) {
                        数组.remove(索引);
                    }
                    if (存储.写入文档(路径, 根)) {
                        刷新();
                        应用配置(标识, 设置, 状态);
                    }
                })
                .setNegativeButton("取消", null)
                .show();
    }

}

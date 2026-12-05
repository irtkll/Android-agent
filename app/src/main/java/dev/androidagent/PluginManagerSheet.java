package dev.androidagent;

import android.app.Activity;
import android.graphics.Color;
import android.text.Editable;
import android.text.TextWatcher;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import com.google.android.material.bottomsheet.BottomSheetDialog;
import com.google.android.material.card.MaterialCardView;
import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * 插件管理底部面板：读取宿主插件列表、搜索、启停和冲突提示。
 *
 * 面板自身管理异步加载与重载；设置页只提供“状态已变化”回调，用于刷新
 * 依赖插件状态的摘要，不把插件依赖/冲突判断搬进 Java。
 */
final class PluginManagerSheet {
    interface 监听 {
        void 状态已变化();
    }

    private final Activity 宿主;
    private final 监听 监听;
    private BottomSheetDialog 面板;

    PluginManagerSheet(Activity 宿主, 监听 监听) {
        this.宿主 = 宿主;
        this.监听 = 监听;
    }

    void show() {
        if (面板 != null && 面板.isShowing()) {
            return;
        }
        new Thread(() -> {
            String json = AgentBridge.nativePlugins();
            宿主.runOnUiThread(() -> {
                if (宿主.isFinishing() || 宿主.isDestroyed()) {
                    return;
                }
                if (json == null) {
                    Toast.makeText(宿主, "无法读取插件列表",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                try {
                    显示(new JSONObject(json));
                } catch (JSONException 异常) {
                    Toast.makeText(宿主, "插件列表格式错误",
                            Toast.LENGTH_SHORT).show();
                }
            });
        }, "settings-plugins").start();
    }

    private void 显示(JSONObject 数据) {
        JSONArray 插件列表 = 数据.optJSONArray("plugins");
        if (插件列表 == null) {
            return;
        }
        JSONArray 冲突列表 = 数据.optJSONArray("conflicts");
        int 表面色 = UiStyle.表面(宿主);
        int 正文色 = UiStyle.正文(宿主);
        int 次要色 = UiStyle.次要正文(宿主);
        int 高表面 = UiStyle.亮面(宿主);
        int 错误色 = UiStyle.错误色(宿主);

        LinearLayout 列表 = new LinearLayout(宿主);
        列表.setOrientation(LinearLayout.VERTICAL);
        列表.setBackgroundColor(表面色);
        列表.setPadding(dp(18), dp(14), dp(18), dp(28));

        列表.addView(UiStyle.中粗(宿主, "插件管理", 20f, 正文色));
        TextView 说明 = UiStyle.文本(宿主,
                "开关通过宿主控制面立即生效；禁用/启用状态由宿主配置维护。",
                12.5f, 次要色);
        说明.setLineSpacing(0, 1.2f);
        说明.setPadding(0, dp(6), 0, dp(8));
        列表.addView(说明);

        int 停用数量 = 0;
        for (int 索引 = 0; 索引 < 插件列表.length(); 索引++) {
            JSONObject 插件 = 插件列表.optJSONObject(索引);
            if (插件 != null && !插件.optBoolean("enabled", true)) {
                停用数量++;
            }
        }
        TextView 统计 = UiStyle.文本(宿主,
                "宿主插件 " + 插件列表.length() + " 个"
                        + (停用数量 > 0 ? " · 已停用 " + 停用数量 + " 个" : ""),
                11.5f, 次要色);
        统计.setPadding(0, 0, 0, dp(8));
        列表.addView(统计);

        if (冲突列表 != null && 冲突列表.length() > 0) {
            StringBuilder 文本 = new StringBuilder();
            for (int 索引 = 0; 索引 < 冲突列表.length(); 索引++) {
                JSONArray 对 = 冲突列表.optJSONArray(索引);
                if (对 == null) {
                    continue;
                }
                if (文本.length() > 0) {
                    文本.append("；");
                }
                文本.append("存在互斥插件同时启用：");
                for (int 位 = 0; 位 < 对.length(); 位++) {
                    if (位 > 0) {
                        文本.append(" / ");
                    }
                    文本.append(对.optString(位, ""));
                }
            }
            TextView 冲突 = UiStyle.文本(宿主, 文本.toString(), 12f, 错误色);
            冲突.setLineSpacing(0, 1.2f);
            冲突.setPadding(0, 0, 0, dp(8));
            列表.addView(冲突);
        }

        EditText 搜索 = new EditText(宿主);
        搜索.setHint("搜索插件名称或标识");
        搜索.setSingleLine(true);
        搜索.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        搜索.setTextColor(正文色);
        搜索.setHintTextColor(次要色);
        列表.addView(搜索, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));

        List<View> 行列表 = new ArrayList<>();
        List<String> 键列表 = new ArrayList<>();
        for (int 索引 = 0; 索引 < 插件列表.length(); 索引++) {
            JSONObject 插件 = 插件列表.optJSONObject(索引);
            if (插件 == null) {
                continue;
            }
            添加插件行(列表, 插件, 高表面, 正文色, 次要色, 错误色,
                    行列表, 键列表);
        }

        搜索.addTextChangedListener(new TextWatcher() {
            @Override
            public void beforeTextChanged(CharSequence s, int start, int count,
                                          int after) {
            }

            @Override
            public void onTextChanged(CharSequence s, int start, int before,
                                      int count) {
            }

            @Override
            public void afterTextChanged(Editable s) {
                String 关键字 = s.toString().trim().toLowerCase(Locale.US);
                for (int 索引 = 0; 索引 < 行列表.size(); 索引++) {
                    行列表.get(索引).setVisibility(
                            关键字.isEmpty() ||
                                    键列表.get(索引).contains(关键字)
                                    ? View.VISIBLE : View.GONE);
                }
            }
        });

        ScrollView 滚动 = new ScrollView(宿主);
        滚动.setFillViewport(true);
        滚动.addView(列表);
        面板 = new BottomSheetDialog(宿主);
        面板.setContentView(滚动);
        UiStyle.配置整页面板(面板, 宿主, 0.9f, false);
        面板.setOnDismissListener(d -> 面板 = null);
        面板.show();
        面板返回.绑定(面板);
    }

    private void 添加插件行(LinearLayout 列表, JSONObject 插件,
                              int 高表面, int 正文色, int 次要色, int 错误色,
                              List<View> 行列表, List<String> 键列表) {
        String 标识 = 插件.optString("id", "");
        String 名称 = 插件.optString("name", 标识);
        String 版本 = 插件.optString("version", "");
        String 描述 = 插件.optString("description", "");
        boolean 启用 = 插件.optBoolean("enabled", true);
        String 依赖 = 数组文本(插件.optJSONArray("dependencies"));
        String 提供 = 数组文本(插件.optJSONArray("provides"));
        String 平替 = 数组文本(插件.optJSONArray("replaces"));

        MaterialCardView 卡片 = new MaterialCardView(宿主);
        卡片.setCardBackgroundColor(高表面);
        卡片.setRadius(dp(12));
        卡片.setCardElevation(0);
        卡片.setStrokeWidth(0);
        LinearLayout 行 = new LinearLayout(宿主);
        行.setOrientation(LinearLayout.VERTICAL);
        行.setPadding(dp(14), dp(10), dp(8), dp(12));

        LinearLayout 标题行 = new LinearLayout(宿主);
        标题行.setOrientation(LinearLayout.HORIZONTAL);
        标题行.setGravity(Gravity.CENTER_VERTICAL);
        LinearLayout 文本列 = new LinearLayout(宿主);
        文本列.setOrientation(LinearLayout.VERTICAL);

        TextView 插件名 = UiStyle.文本(宿主,
                名称.isEmpty() ? 标识 : 名称, 14f, 正文色);
        文本列.addView(插件名);

        TextView 元信息 = UiStyle.文本(宿主,
                标识 + (版本.isEmpty() ? "" : " · v" + 版本), 11f, 次要色);
        文本列.addView(元信息);

        TextView 状态 = UiStyle.文本(宿主, 插件状态文本(启用), 11f,
                启用 ? 次要色 : 错误色);
        文本列.addView(状态);

        标题行.addView(文本列, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        Switch 开关 = new Switch(宿主);
        开关.setChecked(启用);
        开关.setShowText(false);
        开关.setContentDescription("启用插件 " + 标识);
        final boolean[] 忽略 = {false};
        开关.setOnCheckedChangeListener((button, 选中) -> {
            if (忽略[0]) {
                return;
            }
            忽略[0] = true;
            button.setEnabled(false);
            状态.setText(选中 ? "正在启用…" : "正在停用…");
            状态.setTextColor(次要色);
            new Thread(() -> {
                String 结果 = AgentBridge.nativePluginSetEnabledResult(
                        标识, 选中);
                boolean 成功 = false;
                String 错误 = "";
                String 警告 = "";
                try {
                    JSONObject 对象 = new JSONObject(
                            结果 == null ? "{}" : 结果);
                    成功 = 对象.optBoolean("ok", false);
                    错误 = 对象.optString("error", "");
                    警告 = 对象.optString("warning", "");
                    if (!成功 && 错误.isEmpty()) {
                        错误 = 结果 == null ? "宿主没有返回结果"
                                : "宿主拒绝了这次插件切换";
                    }
                } catch (JSONException 异常) {
                    错误 = "插件切换结果格式错误";
                }
                final boolean 最终成功 = 成功;
                final String 最终错误 = 错误;
                final String 最终警告 = 警告;
                宿主.runOnUiThread(() -> {
                    if (宿主.isFinishing() || 宿主.isDestroyed()) {
                        return;
                    }
                    忽略[0] = true;
                    button.setEnabled(true);
                    button.setChecked(最终成功 ? 选中 : !选中);
                    忽略[0] = false;
                    if (最终成功) {
                        状态.setText(插件状态文本(选中));
                        状态.setTextColor(选中 ? 次要色 : 错误色);
                        if (监听 != null) {
                            监听.状态已变化();
                        }
                        重新加载();
                        if (!最终警告.isEmpty()) {
                            Toast.makeText(宿主,
                                    "已生效，但配置未保存：" + 最终警告,
                                    Toast.LENGTH_LONG).show();
                        }
                        return;
                    }
                    状态.setText(插件状态文本(!选中));
                    状态.setTextColor(!选中 ? 错误色 : 次要色);
                    new MaterialAlertDialogBuilder(宿主)
                            .setTitle((选中 ? "无法启用 " : "无法停用 ")
                                    + 标识)
                            .setMessage(最终错误)
                            .setPositiveButton("知道了", null)
                            .show();
                });
            }, "plugin-toggle-" + 标识).start();
        });
        标题行.addView(开关, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.WRAP_CONTENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        行.addView(标题行);

        if (!描述.isEmpty()) {
            TextView 插件描述 = UiStyle.文本(宿主, 描述, 12f, 次要色);
            插件描述.setLineSpacing(0, 1.15f);
            插件描述.setPadding(0, dp(4), dp(8), 0);
            行.addView(插件描述);
        }
        if (!依赖.isEmpty() || !提供.isEmpty() || !平替.isEmpty()) {
            StringBuilder 文本 = new StringBuilder();
            if (!依赖.isEmpty()) {
                文本.append("依赖：").append(依赖);
            }
            if (!提供.isEmpty()) {
                if (文本.length() > 0) {
                    文本.append("  ");
                }
                文本.append("提供：").append(提供);
            }
            if (!平替.isEmpty()) {
                if (文本.length() > 0) {
                    文本.append("  ");
                }
                文本.append("平替：").append(平替);
            }
            TextView 关系 = UiStyle.文本(宿主, 文本.toString(), 11.5f, 次要色);
            关系.setPadding(0, dp(2), dp(8), 0);
            行.addView(关系);
        }
        卡片.addView(行);
        LinearLayout.LayoutParams 卡片参数 =
                new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT,
                        ViewGroup.LayoutParams.WRAP_CONTENT);
        卡片参数.topMargin = dp(8);
        列表.addView(卡片, 卡片参数);
        行列表.add(卡片);
        键列表.add((名称 + " " + 标识 + " " + 描述 + " " + 依赖 + " "
                + 提供 + " " + 平替).toLowerCase(Locale.US));
    }

    /** 启停后重新拉宿主列表，避免依赖和状态停留在旧快照。 */
    private void 重新加载() {
        if (面板 == null) {
            return;
        }
        new Thread(() -> {
            String json = AgentBridge.nativePlugins();
            宿主.runOnUiThread(() -> {
                if (宿主.isFinishing() || 宿主.isDestroyed()) {
                    return;
                }
                if (json == null) {
                    Toast.makeText(宿主, "无法刷新插件列表",
                            Toast.LENGTH_SHORT).show();
                    return;
                }
                if (面板 != null) {
                    面板.dismiss();
                    面板 = null;
                }
                try {
                    显示(new JSONObject(json));
                } catch (JSONException 异常) {
                    Toast.makeText(宿主, "插件列表格式错误",
                            Toast.LENGTH_SHORT).show();
                }
            });
        }, "settings-plugins-refresh").start();
    }

    private int dp(int 值) {
        return UiStyle.dp(宿主, 值);
    }

    private static String 数组文本(JSONArray 数组) {
        if (数组 == null || 数组.length() == 0) {
            return "";
        }
        StringBuilder 文本 = new StringBuilder();
        for (int 索引 = 0; 索引 < 数组.length(); 索引++) {
            if (文本.length() > 0) {
                文本.append("、");
            }
            文本.append(数组.optString(索引, ""));
        }
        return 文本.toString();
    }

    private static String 插件状态文本(boolean 启用) {
        return 启用 ? "运行中" : "已停用";
    }
}

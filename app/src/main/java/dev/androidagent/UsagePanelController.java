package dev.androidagent;

import android.graphics.Color;
import android.util.TypedValue;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.appcompat.app.AlertDialog;

import com.google.android.material.color.MaterialColors;
import com.google.android.material.dialog.MaterialAlertDialogBuilder;

import java.util.Locale;

/** 上下文用量弹窗。只持有 Activity 引用和 ChatState，不参与聊天状态机。 */
final class UsagePanelController {
    private static final String[] 分类名称 = {
            "系统", "用户", "助手", "工具调用", "工具结果", "推理", "工具 Schema"};
    private static final int[] 分类颜色 = {
            0xFFA9C4FF, 0xFF7BEAC5, 0xFF7DD3FC, 0xFFF4C77B,
            0xFFF0A6CA, 0xFFC4B5FD, 0xFF5EEAD4};

    private final NativeAgentActivity activity;
    private final ChatState chat;
    private AlertDialog panel;
    private TextView summary;
    private UsageChartView chart;

    UsagePanelController(NativeAgentActivity activity, ChatState chat) {
        this.activity = activity;
        this.chat = chat;
    }

    void updateRing() {
        if (activity.usageRing == null) {
            return;
        }
        long used = chat.inputTokens + chat.outputTokens;
        boolean 有窗口 = chat.contextWindow > 0;
        if (有窗口) {
            activity.usageRing.setUsage(used, chat.contextWindow,
                    chat.cacheRate);
        }
        if (activity.usageText != null) {
            activity.usageText.setVisibility(有窗口 ? View.VISIBLE : View.GONE);
            activity.usageText.setText(activity.usageRing.percentText());
            activity.usageText.setContentDescription(
                    "上下文用量 " + activity.usageRing.percentText());
        }
        refresh();
    }

    void show() {
        if (panel != null && panel.isShowing()) {
            refresh();
            return;
        }
        LinearLayout content = new LinearLayout(activity);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(activity.dp(20), activity.dp(8),
                activity.dp(20), activity.dp(8));
        summary = new TextView(activity);
        summary.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
        summary.setTextColor(MaterialColors.getColor(activity,
                com.google.android.material.R.attr.colorOnSurfaceVariant,
                Color.LTGRAY));
        summary.setLineSpacing(0, 1.25f);
        content.addView(summary, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT));
        chart = new UsageChartView(activity, chat.categoryTokens,
                分类名称, 分类颜色);
        LinearLayout.LayoutParams chartParams = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT);
        chartParams.topMargin = activity.dp(12);
        content.addView(chart, chartParams);
        panel = new MaterialAlertDialogBuilder(activity)
                .setTitle("上下文用量")
                .setView(content)
                .setNeutralButton("运行轨迹", (d, w) -> {
                    TraceUiPlugin plugin = (TraceUiPlugin)
                            AndroidUiHost.get("ui.android.trace");
                    if (plugin != null) {
                        plugin.show(activity);
                    }
                })
                .setPositiveButton("关闭", null)
                .show();
        panel.setOnDismissListener(d -> {
            panel = null;
            summary = null;
            chart = null;
        });
        refresh();
    }

    private void refresh() {
        if (panel == null || !panel.isShowing() || summary == null) {
            return;
        }
        long used = chat.inputTokens + chat.outputTokens;
        String contextText = chat.contextWindow > 0
                ? String.format(Locale.US, "%d / %d tokens（%s）",
                        used, chat.contextWindow,
                        activity.usageRing.percentText())
                : String.format(Locale.US, "%d tokens（窗口未设置）", used);
        String cacheText = chat.cacheValid
                ? String.format(Locale.US,
                        "缓存命中：%.1f%%（读取 %d · 写入 %d）",
                        chat.cacheRate, chat.cacheReadTokens,
                        chat.cacheWriteTokens)
                : "缓存命中：未知（Provider 未返回缓存数据）";
        summary.setText(String.format(Locale.US,
                "上下文：%s\n输入：%d  ·  输出：%d\n生成速度：%.1f tok/s\n%s\n%s",
                contextText, chat.inputTokens, chat.outputTokens,
                chat.tokensPerSecond, activity.首令牌平均文本(), cacheText));
        if (chart != null) {
            chart.setData(chat.categoryTokens);
        }
    }
}
